#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/placement.h"

#include <algorithm>
#include <cmath>

namespace engine {
namespace build {

namespace {

void cross3(const float a[3], const float b[3], float o[3]) {
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}

float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

bool norm3(float v[3]) {
    const float l = std::sqrt(dot3(v, v));
    if (l < 1e-6f) return false;
    v[0] /= l; v[1] /= l; v[2] /= l;
    return true;
}

// An orthonormal frame from a normal and a tangent, as COLUMNS of m:
// (t', n x t', n). The tangent is Gram-Schmidted against the normal.
void frame_of(const float n_in[3], const float t_in[3], float m[9]) {
    float n[3] = {n_in[0], n_in[1], n_in[2]};
    if (!norm3(n)) { n[0] = 0; n[1] = 1; n[2] = 0; }
    float t[3] = {t_in[0], t_in[1], t_in[2]};
    const float d = dot3(t, n);
    for (int k = 0; k < 3; ++k) t[k] -= n[k] * d;
    if (!norm3(t)) {
        const float alt[3] = {0.0f, 1.0f, 0.0f};
        float a2[3] = {1.0f, 0.0f, 0.0f};
        if (std::fabs(n[1]) < 0.9f) { t[0] = alt[0]; t[1] = alt[1]; t[2] = alt[2]; }
        else { t[0] = a2[0]; t[1] = a2[1]; t[2] = a2[2]; }
        const float d2 = dot3(t, n);
        for (int k = 0; k < 3; ++k) t[k] -= n[k] * d2;
        norm3(t);
    }
    float b[3];
    cross3(n, t, b);
    m[0] = t[0]; m[3] = b[0]; m[6] = n[0];
    m[1] = t[1]; m[4] = b[1]; m[7] = n[1];
    m[2] = t[2]; m[5] = b[2]; m[8] = n[2];
}

// r = a * b^T, both column-major 3x3.
void mul_abt(const float a[9], const float b[9], float r[9]) {
    for (int c = 0; c < 3; ++c)
        for (int row = 0; row < 3; ++row) {
            float s = 0.0f;
            for (int k = 0; k < 3; ++k) s += a[k * 3 + row] * b[k * 3 + c];
            r[c * 3 + row] = s;
        }
}

void quat_of(const float m[9], float q[4]) {
    const float tr = m[0] + m[4] + m[8];
    if (tr > 0.0f) {
        const float s = std::sqrt(tr + 1.0f) * 2.0f;
        q[3] = 0.25f * s;
        q[0] = (m[5] - m[7]) / s;
        q[1] = (m[6] - m[2]) / s;
        q[2] = (m[1] - m[3]) / s;
    } else if (m[0] > m[4] && m[0] > m[8]) {
        const float s = std::sqrt(1.0f + m[0] - m[4] - m[8]) * 2.0f;
        q[3] = (m[5] - m[7]) / s;
        q[0] = 0.25f * s;
        q[1] = (m[3] + m[1]) / s;
        q[2] = (m[6] + m[2]) / s;
    } else if (m[4] > m[8]) {
        const float s = std::sqrt(1.0f + m[4] - m[0] - m[8]) * 2.0f;
        q[3] = (m[6] - m[2]) / s;
        q[0] = (m[3] + m[1]) / s;
        q[1] = 0.25f * s;
        q[2] = (m[7] + m[5]) / s;
    } else {
        const float s = std::sqrt(1.0f + m[8] - m[0] - m[4]) * 2.0f;
        q[3] = (m[1] - m[3]) / s;
        q[0] = (m[6] + m[2]) / s;
        q[1] = (m[7] + m[5]) / s;
        q[2] = 0.25f * s;
    }
}

void quat_mul(const float a[4], const float b[4], float o[4]) {
    o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

void quat_axis(const float axis[3], float radians, float q[4]) {
    float a[3] = {axis[0], axis[1], axis[2]};
    if (!norm3(a)) { a[0] = 0; a[1] = 1; a[2] = 0; }
    const float s = std::sin(radians * 0.5f);
    q[0] = a[0] * s; q[1] = a[1] * s; q[2] = a[2] * s;
    q[3] = std::cos(radians * 0.5f);
}

void quat_conj(const float q[4], float o[4]) {
    o[0] = -q[0]; o[1] = -q[1]; o[2] = -q[2]; o[3] = q[3];
}

// A piece's own box centre and half-extents in its MODEL frame. The origin
// is the middle of the foot, so the centre is not zero.
void local_box(const PieceDef& d, float c[3], float h[3]) {
    for (int k = 0; k < 3; ++k) {
        c[k] = 0.5f * (d.lo[k] + d.hi[k]);
        h[k] = 0.5f * (d.hi[k] - d.lo[k]);
    }
}

// A placed piece's world-space box: the eight corners of its model box,
// turned and bounded. Structures keeps its own copy of this and keeps it
// private, and eight points is not worth widening that interface for.
void world_box(const PieceDef& d, const Placed& q, float lo[3], float hi[3]) {
    for (int k = 0; k < 3; ++k) { lo[k] = 1e30f; hi[k] = -1e30f; }
    for (int c = 0; c < 8; ++c) {
        const float l[3] = {(c & 1) ? d.hi[0] : d.lo[0], (c & 2) ? d.hi[1] : d.lo[1],
                            (c & 4) ? d.hi[2] : d.lo[2]};
        float w[3];
        piece_point(q.pos, q.rot, l, w);
        for (int k = 0; k < 3; ++k) {
            lo[k] = (std::min)(lo[k], w[k]);
            hi[k] = (std::max)(hi[k], w[k]);
        }
    }
}

}  // namespace

const char* snap_mode_name(SnapMode m) {
    switch (m) {
        case SnapMode::Auto:   return "auto";
        case SnapMode::Edge:   return "edge";
        case SnapMode::Corner: return "corner";
        case SnapMode::Free:   return "free";
    }
    return "auto";
}

Ghost Placement::solve(const Aim& a) {
    Ghost g;
    g.type = a.type;
    if (!table_ || !str_ || !table_->valid(a.type)) {
        g.why = "nothing in hand";
        return g;
    }
    const PieceDef& d = (*table_)[a.type];
    const float step = a.turn * kTurnStep * 3.14159265f / 180.0f;
    const float up[3] = {0.0f, 1.0f, 0.0f};

    // Where the player is pointing at the WORLD: the ground the ray met,
    // or the end of the reach. A fallback only -- a snapped piece is placed
    // in its target's frame and never consults it.
    float at[3];
    if (a.has_ground) {
        for (int k = 0; k < 3; ++k) at[k] = a.ground[k];
    } else {
        for (int k = 0; k < 3; ++k) at[k] = a.eye[k] + a.dir[k] * a.reach;
    }

    bool have = false;

    if (a.mode != SnapMode::Free) {
        // --- 1. THE TARGET PIECE, by the ray -----------------------------
        // The piece the ray hits, else the piece of closest approach.
        const std::vector<Placed>& placed = str_->pieces();
        // Smaller is better; 1e30 means "not a candidate at all". The
        // measure is the piece's BOX to the AIM POINT, not its centre to
        // the ray: a centre is 1 m inside a 2 m wall, so a player
        // standing beside a run and pointing at the ground beyond its end
        // misses it by the width of the piece they are trying to extend.
        // The box also makes a big piece as easy to hit as a small one,
        // which the centre does the opposite of.
        auto score_of = [&](const Placed& q) {
            float lo[3], hi[3];
            world_box((*table_)[q.type], q, lo, hi);
            const float c[3] = {0.5f * (lo[0] + hi[0]), 0.5f * (lo[1] + hi[1]),
                                0.5f * (lo[2] + hi[2])};
            const float hx = c[0] - a.hand[0], hy = c[1] - a.hand[1], hz = c[2] - a.hand[2];
            if (hx * hx + hy * hy + hz * hz > (a.reach + 2.5f) * (a.reach + 2.5f)) return 1e30f;
            float s = 0.0f;
            for (int k = 0; k < 3; ++k) {
                const float o = (std::max)(0.0f, (std::max)(lo[k] - at[k], at[k] - hi[k]));
                s += o * o;
            }
            s = std::sqrt(s);
            return s > kTargetRadius ? 1e30f : s;
        };

        uint32_t tid = 0;
        float tscore = 1e30f;
        uint32_t rid = 0;
        float rdist = 0.0f;
        const bool ray_hit = str_->aim(a.eye, a.dir, a.hand, a.reach, rid, rdist);
        if (ray_hit) {
            tid = rid;
            tscore = 0.0f;         // what you are LOOKING at beats every near miss
        } else {
            for (const Placed& q : placed) {
                const float sc = score_of(q);
                if (sc >= tscore) continue;
                tscore = sc;
                tid = q.id;
            }
        }
        // HYSTERESIS. What was already chosen keeps it unless the new one
        // is clearly better: two numbers of state, and the difference
        // between a ghost that feels solid and one that feels nervous.
        if (hold_target_ && hold_target_ != tid) {
            const Placed* hq = str_->find(hold_target_);
            if (hq) {
                const float hs = score_of(*hq);
                if (hs < 1e29f && hs < tscore + kHoldTarget) tid = hold_target_;
            }
        }
        // Where ON the target the aim fell: the ray's own hit when it met
        // this piece, else the point the player is pointing at in the
        // world. Both are on the ray; the first is exact.
        float hit[3] = {at[0], at[1], at[2]};
        if (ray_hit && tid == rid)
            for (int k = 0; k < 3; ++k) hit[k] = a.eye[k] + a.dir[k] * rdist;

        // THE STEP BELONGS TO THE TARGET. Looking at a different piece
        // starts again at the join the aim and the pose rule choose:
        // "the third join of whatever I happen to be pointing at" is
        // not a thing anyone means, and carrying the offset across
        // would land somewhere different for every piece.
        if (tid != cycle_target_) { cycle_ = 0; cycle_target_ = tid; }

        const Placed* q = tid ? str_->find(tid) : nullptr;
        if (q) {
            const PieceDef& qd = (*table_)[q->type];
            // --- 2. THE EDGE, in the target's OWN frame ------------------
            // The aim, taken into the target's model space and normalised
            // by its half-extents, is a point in a unit box; the nearest
            // mating socket to it, in the SAME normalised space, is the
            // edge being pointed at.
            //
            // It was the socket whose outward NORMAL that direction most
            // agreed with, which is a sign test and distinguishes FACES.
            // That cannot see a floor: a wall only mates with a floor's
            // five DECK sockets and every one of them points (0, 1, 0),
            // so all five scored the same and the first always won. A
            // wall could be put on one edge of a floor and no other, from
            // anywhere, in any snap mode -- found by playing it. Distance
            // in the normalised box is the same idea done on POSITIONS,
            // and it tells apart sockets that share a face.
            float inv[4];
            quat_conj(q->rot, inv);
            const float rel[3] = {hit[0] - q->pos[0], hit[1] - q->pos[1], hit[2] - q->pos[2]};
            float loc[3];
            piece_dir(inv, rel, loc);
            float qc[3], qh[3];
            local_box(qd, qc, qh);
            float dn[3];
            for (int k = 0; k < 3; ++k) {
                // A 12 cm thickness must not dominate: a tenth of a metre
                // off a wall's face is not "strongly towards its front".
                const float scale = (std::max)(qh[k], 0.25f);
                dn[k] = (loc[k] - qc[k]) / scale;
            }

            // A socket's own place in that same unit box.
            auto socket_dn = [&](const SnapPoint& w, float o[3]) {
                for (int k = 0; k < 3; ++k) {
                    const float scale = (std::max)(qh[k], 0.25f);
                    o[k] = (w.p[k] - qc[k]) / scale;
                }
            };
            auto edge_dist = [&](const SnapPoint& w) {
                float sn[3];
                socket_dn(w, sn);
                const float ex = dn[0] - sn[0], ey = dn[1] - sn[1], ez = dn[2] - sn[2];
                return std::sqrt(ex * ex + ey * ey + ez * ez);
            };

            int best_edge = -1;
            float best_d = 1e30f;
            int cands = 0;
            for (size_t i = 0; i < qd.snaps.size(); ++i) {
                const SnapPoint& w = qd.snaps[i];
                if (w.corner) continue;      // a corner is the END of an edge now
                bool mates = false;
                for (const SnapPoint& s : d.snaps)
                    if (!s.corner && snap_mates(s.kind, w.kind)) { mates = true; break; }
                if (!mates) continue;
                ++cands;
                const float sc = edge_dist(w);
                if (sc >= best_d) continue;
                best_d = sc;
                best_edge = int(i);
            }
            g.candidates = cands;
            if (hold_target_ == tid && hold_edge_ >= 0 && hold_edge_ < int(qd.snaps.size()) &&
                best_edge >= 0 && hold_edge_ != best_edge) {
                const SnapPoint& hw = qd.snaps[size_t(hold_edge_)];
                if (!hw.corner && edge_dist(hw) < best_d + kHoldEdge) best_edge = hold_edge_;
            }

            const int aim_edge = best_edge;

            if (best_edge >= 0) {
                // --- 3. PLACE IN THE TARGET'S FRAME ----------------------
                // EVERY JOIN THESE TWO PIECES COULD MAKE, in table order:
                // the target's edges, and under each the ghost's sockets
                // that mate with it. The aim picks the edge and the pose
                // rule picks the socket; R steps on from there.
                //
                // This is what decision 9b put off, and it was awkward
                // only while a candidate was "the nearest socket
                // anywhere in reach": that list reordered itself as the
                // camera breathed, so an index into it meant nothing one
                // frame to the next. Target-first solving made it "this
                // target's edges", which is as stable as the target, and
                // the target has hysteresis. What was left was an index
                // and a key.
                struct Join { short edge, sock; };
                Join joins[kMaxJoins];
                int njoins = 0;
                for (size_t i = 0; i < qd.snaps.size() && njoins < kMaxJoins; ++i) {
                    if (qd.snaps[i].corner) continue;
                    for (size_t j = 0; j < d.snaps.size() && njoins < kMaxJoins; ++j) {
                        if (d.snaps[j].corner) continue;
                        if (!snap_mates(d.snaps[j].kind, qd.snaps[i].kind)) continue;
                        joins[njoins].edge = short(i);
                        joins[njoins].sock = short(j);
                        ++njoins;
                    }
                }
                g.candidates = njoins;

                float spin[4];
                quat_axis(up, step, spin);
                // The pose a join implies: the ghost's socket normal
                // nose to nose with the target's and their tangents
                // agreeing fixes the whole rotation, and the player's
                // own turn is then applied about world up.
                auto pose_of = [&](int edge, int sock, float out[4]) {
                    const SnapPoint& ww = qd.snaps[size_t(edge)];
                    const SnapPoint& ss = d.snaps[size_t(sock)];
                    float wn2[3], wt2[3];
                    piece_dir(q->rot, ww.n, wn2);
                    piece_dir(q->rot, ww.t, wt2);
                    const float back[3] = {-wn2[0], -wn2[1], -wn2[2]};
                    float tf[9], sf[9], m[9], base[4];
                    frame_of(back, wt2, tf);
                    frame_of(ss.n, ss.t, sf);
                    mul_abt(tf, sf, m);
                    quat_of(m, base);
                    quat_mul(spin, base, out);
                };

                // THE DEFAULT is the aim's edge, and of its sockets the
                // one whose pose comes out NEAREST THE TARGET'S, so a
                // run keeps one facing instead of flipping between two
                // that are geometrically alike.
                int chosen = -1;
                float best_align = -1.0f;
                for (int c = 0; c < njoins; ++c) {
                    if (joins[c].edge != short(best_edge)) continue;
                    float cand[4];
                    pose_of(joins[c].edge, joins[c].sock, cand);
                    const float al = std::fabs(cand[0] * q->rot[0] + cand[1] * q->rot[1] +
                                               cand[2] * q->rot[2] + cand[3] * q->rot[3]);
                    if (al <= best_align) continue;
                    best_align = al;
                    chosen = c;
                }
                // THE STEP IS HELD, NOT THE JOIN. The aim still decides
                // where the cycle starts, so walking round a piece does
                // not carry the player's choice with it -- and a key
                // that meant "the third join of whatever is nearest"
                // would land somewhere different every time the nearest
                // thing changed.
                if (chosen >= 0 && njoins > 1 && cycle_) {
                    int n = (chosen + cycle_) % njoins;
                    if (n < 0) n += njoins;
                    chosen = n;
                }
                const int best_sock = chosen >= 0 ? int(joins[chosen].sock) : -1;
                if (chosen >= 0) best_edge = int(joins[chosen].edge);
                g.candidate = chosen;

                if (best_sock >= 0) {
                    const SnapPoint& w = qd.snaps[size_t(best_edge)];
                    float wp[3], wn[3], wt[3];
                    piece_point(q->pos, q->rot, w.p, wp);
                    piece_dir(q->rot, w.n, wn);
                    piece_dir(q->rot, w.t, wt);
                    float rot[4];
                    pose_of(best_edge, best_sock, rot);
                    const SnapPoint& s = d.snaps[size_t(best_sock)];
                    // EDGE VERSUS CORNER, from how far ALONG the edge the
                    // aim fell -- and THE GHOST'S OWN EDGES LAND ON THE
                    // TARGET'S GRID. The slots run from flush at the low
                    // end, one module of the GHOST apart, so two equal
                    // pieces have exactly one -- centred, which is a run
                    // -- and a 1 m panel on a 2 m wall has TWO, each
                    // covering one half of it.
                    // HALF THE EDGE, FROM THE SOCKET ITSELF. It was
                    // measured from the piece's axis-aligned box along
                    // the joint's tangent, which is exact for every edge
                    // that runs along a model axis -- a wall's, a
                    // floor's, a post's, a beam's -- and wrong for a
                    // ROOF's sloping side, where the box's extent along
                    // the slope is the plate's length plus a share of
                    // the thickness: 6 cm per step on a 1 m roof, and it
                    // compounds down a run. piece_table.h sets the span
                    // where the shape's numbers are, a line from the
                    // geometry they also build.
                    const float ghalf = s.span;
                    const float thalf = w.span;
                    const float limit = (std::max)(0.0f, thalf - ghalf);
                    const float rp[3] = {hit[0] - wp[0], hit[1] - wp[1], hit[2] - wp[2]};
                    const float along = dot3(rp, wt);
                    float offset = 0.0f;
                    if (a.mode == SnapMode::Corner) {
                        offset = along < 0.0f ? -limit : limit;
                    } else if (a.mode != SnapMode::Edge && limit > 1e-4f) {
                        // The step was the ghost's HALF-extent and the
                        // lattice ran from the MIDDLE, so that panel had
                        // three slots and the middle one straddled both
                        // halves of the wall -- the slot an aim falls in
                        // most easily, and the one that lines up with
                        // nothing. Found by playing it: "the 1x1 tiles
                        // want to snap centrally, and they should snap to
                        // a quadrant". A WHOLE module from the low end is
                        // what tiles, and it is the same rule for every
                        // ratio of sizes, so nothing is special-cased for
                        // halves.
                        const float quantum = 2.0f * ghalf;
                        if (quantum > 1e-4f) {
                            const float k = std::floor((along + limit) / quantum + 0.5f);
                            offset = (std::min)(limit, -limit + k * quantum);
                        }
                    }
                    const float jp[3] = {wp[0] + wt[0] * offset, wp[1] + wt[1] * offset,
                                         wp[2] + wt[2] * offset};
                    float off[3];
                    piece_dir(rot, s.p, off);
                    have = true;
                    g.snapped = true;
                    g.target = tid;
                    g.target_edge = best_edge;
                    for (int k = 0; k < 3; ++k) {
                        g.pos[k] = jp[k] - off[k];
                        g.joint_p[k] = jp[k];
                        g.joint_t[k] = wt[k];
                    }
                    for (int k = 0; k < 4; ++k) g.rot[k] = rot[k];
                    g.joint_half = (std::min)(ghalf, thalf);
                    hold_target_ = tid;
                    // The AIM's edge, not the cycled one: the cycle is an
                    // offset applied on top each frame, so holding its
                    // result would apply it twice and walk round the list
                    // on its own.
                    hold_edge_ = aim_edge;

                    // The bars to draw: the chosen edge at the JOINT, and
                    // the target's other usable edges where they lie. Each
                    // lifted a hair off the face so it does not fight the
                    // surface it sits on.
                    for (size_t i = 0; i < qd.snaps.size() && g.edges < Ghost::kMaxEdges; ++i) {
                        const SnapPoint& e = qd.snaps[i];
                        if (e.corner) continue;
                        bool mates = false;
                        for (const SnapPoint& s2 : d.snaps)
                            if (!s2.corner && snap_mates(s2.kind, e.kind)) { mates = true; break; }
                        if (!mates) continue;
                        float ep[3], en[3], et[3];
                        piece_point(q->pos, q->rot, e.p, ep);
                        piece_dir(q->rot, e.n, en);
                        piece_dir(q->rot, e.t, et);
                        const bool chosen = int(i) == best_edge;
                        float m2[9], eq[4];
                        frame_of(en, et, m2);      // columns (t, n x t, n)
                        quat_of(m2, eq);
                        // frame_of's x column is the TANGENT, which is
                        // what the bar's own x has to run along.
                        const int k0 = g.edges++;
                        for (int k = 0; k < 3; ++k)
                            g.edge_p[k0][k] = (chosen ? jp[k] : ep[k]) + en[k] * 0.03f;
                        for (int k = 0; k < 4; ++k) g.edge_rot[k0][k] = eq[k];
                        g.edge_half[k0] = chosen ? (std::min)(ghalf, thalf) : e.span;
                        g.edge_chosen[k0] = chosen;
                    }
                }
            }
        }
    }

    // --- free, or nothing to join to -------------------------------------
    if (!have) {
        g.snapped = false;
        g.target = 0;
        for (int k = 0; k < 3; ++k) g.pos[k] = at[k];
        if (a.mode != SnapMode::Free && ground_) g.pos[1] = ground_(at[0], at[2], at[1] + 1.0f);
        // THE LAST PIECE'S FACING CARRIES OVER, and only the very first
        // one FACES THE PLAYER. The first used to take world +x whichever
        // way you walked up, because the only thing in this branch was
        // the player's own turn and the aim's heading sat here unused;
        // and every one after it did the same, so a run of free-standing
        // pieces had to be dialled back to true by hand each time, which
        // is the commonest act in build mode taxed.
        float spin[4];
        quat_axis(up, step, spin);
        if (have_last_) {
            quat_mul(spin, last_rot_, g.rot);
        } else {
            float head = 0.0f;
            if (std::fabs(a.dir[0]) > 1e-5f || std::fabs(a.dir[2]) > 1e-5f) {
                head = std::atan2(-a.dir[0], -a.dir[2]);
                const float quantum = kTurnStep * 3.14159265f / 180.0f;
                head = std::floor(head / quantum + 0.5f) * quantum;
            }
            quat_axis(up, head + step, g.rot);
        }
    }

    // --- may it go there? -------------------------------------------------
    if (str_->overlaps(a.type, g.pos, g.rot, kOverlapSlack)) {
        g.why = "it would go through something";
        return g;
    }
    // Support: the ground, or a placed piece.
    float gy = g.pos[1];
    if (ground_) gy = ground_(g.pos[0], g.pos[2], g.pos[1] + 2.0f);
    g.grounded = ground_ && g.pos[1] - gy < 0.25f && g.pos[1] - gy > -0.6f;
    std::vector<uint32_t> touch;
    str_->touching(a.type, g.pos, g.rot, touch);
    if (!g.grounded && touch.empty()) {
        g.why = str_->pieces().empty() ? "the first piece must stand on the ground"
                                       : "it must touch the ground or something built";
        return g;
    }
    // The station the RECIPE asks for, in reach of the player AND of where
    // the piece would go -- or someone standing at the edge of the ring
    // builds a wall fifty metres further out.
    if (!a.station.empty() && station_) {
        int level = 0;
        g.station = station_(a.station, g.pos, level);
        if (!g.station) {
            g.why = "no " + a.station + " in reach";
            return g;
        }
    }
    g.ok = true;
    return g;
}

}  // namespace build
}  // namespace engine

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/placement.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace engine {
namespace build {

namespace {

const float kPi = 3.14159265358979f;

// HOW FAR THE DOTS REACH from the crosshair. Every snap point this near
// the aim is drawn, so the player can see the whole lattice they are
// building against instead of the one join the solver chose. Wider than
// the snap radius on purpose: the point of them is to show the joins you
// did NOT take, including the one a step to the left would.
const float kMarkRadius = 2.0f;

// HOW MUCH OF ITSELF A JOIN MAY BURY IN WHAT IS ALREADY BUILT before
// the solver stops calling it a join. Nothing is ever REFUSED for
// overlapping (decision 9c stands); this only says what snapping will
// CHOOSE, and free placement still puts a piece anywhere.
//
// It is a SHARE and not a distance, and that is forced rather than
// stylish. A metre of slack cannot tell the two cases apart: two floor
// slabs lying half over each other are 1 m into one another and can be
// separated by lifting one 12 cm, so the shortest way out of a real
// burial is shorter than the thickness a legitimate join buries. What
// separates them is the overlap measured AGAINST THE PIECES -- a wall
// standing on a floor shares 6 cm of a 2 m wall (3%), a beam crossing a
// post 20 cm of a 2 m beam (10%), a roof climbing from another roof
// 17 cm of its 2.17 m box (15%) -- where two pieces laid over each
// other share half of both on some axis, because the lattice can only
// offset them by whole metres along any axis they are whole metres
// through. So a quarter is a gap, not a guess.
const float kBuryShare = 0.25f;

// How near two points must land to be the same join.
const float kSamePoint = 0.01f;

float dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// A yaw, and nothing else. Every piece wants turning about the world
// vertical and only a roof's pitch would want another axis -- and a
// roof's pitch is a parameter of its row, not something the player
// dials. One angle is also what makes `keep_facing` able to invert the
// quaternion exactly.
void quat_yaw(float radians, float q[4]) {
    q[0] = 0.0f;
    q[1] = std::sin(radians * 0.5f);
    q[2] = 0.0f;
    q[3] = std::cos(radians * 0.5f);
}

// A piece's box in the world: its REAL one, not the voxeliser's, which is
// inflated to half a lattice cell on every thin axis and would call a
// wall standing on a floor a burial.
struct Box {
    float c[3];
    float ax[3][3];
    float h[3];
};

void box_of(const PieceDef& d, const float pos[3], const float rot[4], Box& b) {
    float mid[3];
    for (int k = 0; k < 3; ++k) {
        mid[k] = 0.5f * (d.lo[k] + d.hi[k]);
        b.h[k] = 0.5f * (d.hi[k] - d.lo[k]);
    }
    piece_point(pos, rot, mid, b.c);
    const float e[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int k = 0; k < 3; ++k) piece_dir(rot, e[k], b.ax[k]);
}

// HOW MUCH TWO BOXES ARE INSIDE ONE ANOTHER, as a share: along each of
// their six face axes the overlap against the LARGER of the two pieces'
// own extents on that axis, and the LEAST of those six. 0 as soon as one
// axis separates them.
//
// Six axes and not fifteen is EXACT here rather than merely
// conservative, because every pose in this engine is a yaw: the two
// boxes share a vertical axis, so the question is a box overlap in plan
// (two axes from each) and an interval in y, and the nine cross products
// are the degenerate ones.
//
// Least-of-the-axes is what makes a thin piece's honest joins cheap: a
// wall standing on a floor covers the whole slab in plan and is six
// centimetres into it in y, and the y axis is the one that says so.
// Against the LARGER extent for the same reason -- 6 cm is half the
// floor's thickness and 3% of the wall, and it is the wall that is being
// placed into the world rather than threaded through a slab.
float bury_share(const Box& a, const Box& b) {
    const float dc[3] = {b.c[0] - a.c[0], b.c[1] - a.c[1], b.c[2] - a.c[2]};
    float least = 1e30f;
    for (int s = 0; s < 2; ++s) {
        const Box& o = s ? b : a;
        for (int k = 0; k < 3; ++k) {
            const float* ax = o.ax[k];
            const float ra = std::fabs(dot3(a.ax[0], ax)) * a.h[0] +
                             std::fabs(dot3(a.ax[1], ax)) * a.h[1] +
                             std::fabs(dot3(a.ax[2], ax)) * a.h[2];
            const float rb = std::fabs(dot3(b.ax[0], ax)) * b.h[0] +
                             std::fabs(dot3(b.ax[1], ax)) * b.h[1] +
                             std::fabs(dot3(b.ax[2], ax)) * b.h[2];
            const float over = ra + rb - std::fabs(dot3(dc, ax));
            if (over <= 0.0f) return 0.0f;
            const float span = 2.0f * (std::max)(ra, rb);
            const float share = span > 1e-6f ? over / span : 1.0f;
            if (share < least) least = share;
        }
    }
    return least;
}

}  // namespace

const char* snap_mode_name(SnapMode m) { return m == SnapMode::Free ? "free" : "snap"; }

void Placement::keep_facing(const float rot[4]) {
    last_yaw_ = 2.0f * std::atan2(rot[1], rot[3]);
    have_last_ = true;
}

Ghost Placement::solve(const Aim& a) {
    Ghost g;
    g.type = a.type;
    if (!table_ || !str_ || !table_->valid(a.type)) {
        g.why = "nothing in hand";
        return g;
    }
    const PieceDef& d = (*table_)[a.type];
    const float quantum = kTurnStep * kPi / 180.0f;
    if (d.place == PieceDef::PlaceMode::Water) return solve_water(a, d);

    // --- 1. WHICH WAY IT FACES, which the snap never decides -------------
    // The wheel, plus a heading carried over from the last piece put
    // down. A snap cannot change this, so a run of walls keeps one facing
    // by doing nothing at all -- which is what the pose solver and its
    // "prefer the orientation nearest the target's" rule existed to
    // achieve, and achieved only when the guess came out right.
    {
        float head = 0.0f;
        if (have_last_) {
            head = last_yaw_;
        } else if (std::fabs(a.dir[0]) > 1e-5f || std::fabs(a.dir[2]) > 1e-5f) {
            head = std::atan2(-a.dir[0], -a.dir[2]);
        }
        head = std::floor(head / quantum + 0.5f) * quantum;
        quat_yaw(head + float(a.turn) * quantum, g.rot);
    }

    // --- 2. WHERE THE CROSSHAIR IS ---------------------------------------
    // The nearer of what the terrain ray met and what the pieces did. It
    // is two things at once and both matter to step 3: where the ghost
    // sits before any join, and WHICH JOIN THE PLAYER IS POINTING AT.
    //
    // THE REACH IS FROM THE HAND AND THE RAY IS FROM THE EYE, and in
    // third person those are METRES APART -- the drops' own lesson,
    // learned here a second time. `reach` is a distance from the HAND
    // (`Structures::aim` has always read it that way and gates its hit
    // on it), so comparing it against a distance ALONG THE RAY compares
    // two different things: with the camera 4.5 m behind the player, a
    // piece a metre in front of them is 5.5 m along the ray, and
    // `rdist < reach` threw away every piece the aim found more than
    // half a metre ahead. In third person almost nothing was ever the
    // target and the ghost fell back to arm's length from the CAMERA --
    // its own feet -- which from the outside looks like "the model is
    // interfering with raycasting to objects for snapping". The reach
    // is turned into a ray parameter ONCE, here, and the comparison is
    // made along the ray.
    //
    // It is ONLY that comparison. How far the terrain ray looks is the
    // caller's, and clamping its hit to the reach here was tried and
    // put back: it is a refusal the player never asked for, and in the
    // window the ray is already cut to the reach plus the camera's own
    // distance.
    //
    // `a.ground` is already the EDITED surface (the caller's terrain ray
    // marches the edit store), so there is nothing to refine it with: the
    // solver used to overwrite its y from `ground_` and that was only ever
    // a no-op in play and a trap everywhere else -- it dragged a ghost
    // aimed at something ABOVE the terrain down onto the terrain.
    float t_reach = a.reach;
    {
        const float v[3] = {a.hand[0] - a.eye[0], a.hand[1] - a.eye[1], a.hand[2] - a.eye[2]};
        const float along = dot3(v, a.dir);
        const float perp2 = dot3(v, v) - along * along;
        const float r2 = a.reach * a.reach;
        if (perp2 < r2) {
            const float h = along + std::sqrt(r2 - perp2);
            if (h > 0.0f) t_reach = h;
        }
    }
    float at[3];
    bool nothing_hit = true;
    uint32_t hit_piece = 0;
    {
        float t = t_reach;
        if (a.has_ground) {
            const float v[3] = {a.ground[0] - a.eye[0], a.ground[1] - a.eye[1],
                                a.ground[2] - a.eye[2]};
            t = std::sqrt(dot3(v, v));
            nothing_hit = false;
        }
        uint32_t rid = 0;
        float rdist = 0.0f;
        if (str_->aim(a.eye, a.dir, a.hand, a.reach, rid, rdist) && rdist < t) {
            t = rdist;
            nothing_hit = false;
            hit_piece = rid;
        } else if (a.has_ground) {
            // The terrain was the nearest thing hit, so take its own
            // point rather than a reconstruction of it: `a.ground` comes
            // from a ray through the EDITED field, which is the surface
            // a piece set down in a dug pit has to stand on. How FAR
            // that ray looks is the caller's business, not this one's --
            // in the window it is cut to the hand's reach plus the
            // camera's own distance, which is the same correction made
            // in the same place.
            for (int k = 0; k < 3; ++k) at[k] = a.ground[k];
            t = -1.0f;
        }
        if (t >= 0.0f) for (int k = 0; k < 3; ++k) at[k] = a.eye[k] + a.dir[k] * t;
    }
    for (int k = 0; k < 3; ++k) g.pos[k] = at[k];

    // --- 2b. A THING THAT MERELY STANDS ON SOMETHING ----------------------
    // A candle has no business on a lattice meant for walls: it goes
    // where you point, on TOP of whatever is there, and snaps to
    // nothing. The piece says which it is (`placement`), so the next
    // dozen bits of furniture need no code at all.
    //
    // On top, not at the hit: point at the side of a table and the
    // candle belongs on its surface, not halfway down its leg. A piece's
    // box is only yawed, so its world top is its own origin plus the
    // model's -- y is never rotated. The ground needs nothing: `at` is
    // already the EDITED surface where the terrain ray met it.
    if (d.place == PieceDef::PlaceMode::Surface) {
        // A SPIT GOES OVER A FIRE, not on top of it (ADR-017 decision 6):
        // a cooking piece pointed at a fire -- or anywhere within its reach
        // of one -- stands where the fire stands, straddling it. Without
        // this, pointing at the fire stood it on the stones.
        const Placed* fire = nullptr;
        if (d.cooks()) {
            float best = d.cook_fire_m * d.cook_fire_m;
            for (const Placed& f : str_->pieces()) {
                if (!table_->valid(int(f.type)) || !(*table_)[int(f.type)].fuelled()) continue;
                const float dx = f.pos[0] - g.pos[0], dz = f.pos[2] - g.pos[2];
                const float d2 = dx * dx + dz * dz;
                if (f.id == hit_piece || d2 < best) {
                    best = f.id == hit_piece ? -1.0f : d2;
                    fire = &f;
                }
            }
        }
        if (fire) {
            for (int k = 0; k < 3; ++k) g.pos[k] = fire->pos[k];
        } else if (hit_piece) {
            const Placed* on = str_->find(hit_piece);
            if (on && table_->valid(int(on->type)))
                g.pos[1] = on->pos[1] + (*table_)[int(on->type)].hi[1];
        }
        g.snapped = fire != nullptr;
    }

    // --- 3. THE JOIN ------------------------------------------------------
    // Still a pure TRANSLATION, and still the ghost never turns. What
    // changed is WHICH pair of points is chosen, because the first
    // version's "nearest pair" could not place two 2 x 2 pieces side by
    // side at all, and the arithmetic of that is worth writing down.
    //
    // Point anywhere on a 2 x 2 floor's own top face, with a 2 x 2 floor
    // in hand. The ghost is put at the hit point, so its lattice is the
    // target's lattice shifted by the aim's offset from the target's
    // centre, which is at most 1 m. Every pair that can be chosen moves
    // the ghost's centre onto a whole metre of the target's -- 0, +-1 or
    // +-2 m -- and the NEAREST such metre is whichever is nearest the aim
    // offset, which is +-1 or 0: always a half or whole burial. The tile
    // beside it, at +-2, is only the nearest pair once the aim is 1.5 m
    // from the target's centre, which is half a metre PAST its edge --
    // off the piece, onto whatever is there, and over nothing at all when
    // extending a deck out into the air. Hence "very difficult to
    // intuitively place/snap 2 x 2 pieces together".
    //
    // Three rules fix it, and each does one job:
    //
    // A JOIN IS MEASURED FROM THE CROSSHAIR AS WELL AS FROM THE GHOST.
    // A candidate's cost is the SMALLER of "how far the target point is
    // from where you are pointing" and "how far the ghost has to move".
    // The second is the old rule and keeps the old gesture working --
    // point at where the piece goes and the nearest join pulls it in.
    // The first adds the gesture that was missing: point AT a join. Note
    // what it does to the choice -- the cost of pointing at a join does
    // not depend on which of the ghost's own points mates to it, so all
    // of them tie and the next rule decides. The crosshair picks the
    // JOIN; the alignment picks the MATE.
    //
    // A JOIN MAY NOT BURY THE GHOST in what is already built (kBuryShare
    // above). This is what removes the half-overlaps, and it is the one
    // thing the old rule could not express: the overlapping placements
    // are not merely worse than the tiling one, they are not placements
    // at all. It is every nearby piece and not only the one being joined
    // to, because the next rule would otherwise score a ghost laid
    // exactly over some third piece as a perfect fit -- which it is,
    // arithmetically, and nobody wants it.
    //
    // THE BIGGEST JOIN WINS: of what is left, the placement that lands
    // the most of the ghost's own points on points already there. A 2 x 2
    // meeting a 2 x 2 along a whole edge shares three points; the same
    // tile slid a module sideways shares two; corner to corner, one. So
    // like meets like, which is what a player means by placing floors
    // contiguously, and it costs no special case for edges -- an edge is
    // just where several points agree at once. It also settles things no
    // single pair can see: a 2 m beam laid across two posts 2 m apart
    // meets BOTH their heads, where the same beam centred on one post
    // meets one, so the portal frame falls out of the count.
    //
    // Ties after all three go to the shortest move, which is the old
    // rule again, and the first found after that.
    if (d.place != PieceDef::PlaceMode::Surface && a.mode != SnapMode::Free &&
        !d.snaps.empty()) {
        static const int kMaxPts = 256;
        float gw[kMaxPts][3];
        const int ng = (std::min)(int(d.snaps.size()), kMaxPts);
        for (int i = 0; i < ng; ++i) piece_point(g.pos, g.rot, d.snaps[size_t(i)].p, gw[i]);

        // Everything near enough to matter, gathered once: the pieces as
        // boxes (for the burial test) and their points in the world (for
        // the joins, the dots and the alignment count).
        std::vector<Box> boxes;
        std::vector<uint32_t> ids;
        std::vector<float> pts;     // xyz triples
        std::vector<int> owner;     // into boxes, per point
        std::vector<int> mark_of;   // into g.mark_p, per point, -1 undrawn
        {
            // The ghost can end up a join away from the aim, so the
            // gather has to cover where it LANDS as well as where it
            // starts: the move is at most the snap radius plus the
            // ghost's own reach, and a piece matters out to the two
            // radii beyond that.
            const float gather = 2.0f * d.radius + (std::max)(kMarkRadius, radius_);
            const std::vector<Placed>& placed = str_->pieces();
            for (size_t pi = 0; pi < placed.size(); ++pi) {
                const Placed& q = placed[pi];
                if (!table_->valid(q.type)) continue;
                const PieceDef& qd = (*table_)[q.type];
                const float off[3] = {q.pos[0] - at[0], q.pos[1] - at[1], q.pos[2] - at[2]};
                const float reach = gather + qd.radius;
                if (dot3(off, off) > reach * reach) continue;
                const int bi = int(boxes.size());
                boxes.push_back(Box());
                box_of(qd, q.pos, q.rot, boxes[size_t(bi)]);
                ids.push_back(q.id);
                for (size_t si = 0; si < qd.snaps.size(); ++si) {
                    float wp[3];
                    piece_point(q.pos, q.rot, qd.snaps[si].p, wp);
                    const float e[3] = {wp[0] - at[0], wp[1] - at[1], wp[2] - at[2]};
                    int mk = -1;
                    if (dot3(e, e) <= kMarkRadius * kMarkRadius && g.marks < Ghost::kMaxMarks) {
                        mk = g.marks++;
                        for (int k = 0; k < 3; ++k) g.mark_p[mk][k] = wp[k];
                    }
                    for (int k = 0; k < 3; ++k) pts.push_back(wp[k]);
                    owner.push_back(bi);
                    mark_of.push_back(mk);
                }
            }
        }

        // Every pair worth looking at, cheapest first.
        struct Cand { int si; int gi; float cost; };
        std::vector<Cand> cand;
        const int npts = int(pts.size() / 3);
        for (int si = 0; si < npts; ++si) {
            const float* s = &pts[size_t(si) * 3];
            const float ea[3] = {s[0] - at[0], s[1] - at[1], s[2] - at[2]};
            const float da = std::sqrt(dot3(ea, ea));
            for (int gi = 0; gi < ng; ++gi) {
                const float eg[3] = {s[0] - gw[gi][0], s[1] - gw[gi][1], s[2] - gw[gi][2]};
                const float cost = (std::min)(da, std::sqrt(dot3(eg, eg)));
                if (cost > radius_) continue;
                Cand c;
                c.si = si;
                c.gi = gi;
                c.cost = cost;
                cand.push_back(c);
            }
        }
        std::sort(cand.begin(), cand.end(),
                  [](const Cand& x, const Cand& y) { return x.cost < y.cost; });

        bool found = false;
        float best_cost = 0.0f, best_len = 0.0f;
        int best_share = -1, best_si = -1;
        float move[3] = {0.0f, 0.0f, 0.0f};
        int tested = 0;
        for (size_t ci = 0; ci < cand.size(); ++ci) {
            // Once something has been found, only what ties with it on
            // cost can still win -- the alignment count breaks that tie
            // and nothing else reopens it.
            if (found && cand[ci].cost > best_cost + 1e-3f) break;
            if (!found && ++tested > 256) break;
            const float* s = &pts[size_t(cand[ci].si) * 3];
            const float* gp = gw[cand[ci].gi];
            const float t[3] = {s[0] - gp[0], s[1] - gp[1], s[2] - gp[2]};
            const float pos2[3] = {g.pos[0] + t[0], g.pos[1] + t[1], g.pos[2] + t[2]};
            Box gb;
            box_of(d, pos2, g.rot, gb);
            bool buried = false;
            for (size_t bi = 0; bi < boxes.size() && !buried; ++bi)
                if (bury_share(gb, boxes[bi]) > kBuryShare) buried = true;
            if (buried) continue;
            // HOW BIG THE JOIN IS: the ghost's own points that land on a
            // point already there.
            int share = 0;
            for (int i = 0; i < ng; ++i) {
                const float p[3] = {gw[i][0] + t[0], gw[i][1] + t[1], gw[i][2] + t[2]};
                for (int oi = 0; oi < npts; ++oi) {
                    const float* o = &pts[size_t(oi) * 3];
                    const float e[3] = {o[0] - p[0], o[1] - p[1], o[2] - p[2]};
                    if (dot3(e, e) <= kSamePoint * kSamePoint) { ++share; break; }
                }
            }
            const float len = std::sqrt(dot3(t, t));
            if (!found) best_cost = cand[ci].cost;
            if (found && (share < best_share || (share == best_share && len >= best_len - 1e-4f)))
                continue;
            found = true;
            best_share = share;
            best_len = len;
            best_si = cand[ci].si;
            for (int k = 0; k < 3; ++k) move[k] = t[k];
        }

        if (found) {
            g.snapped = true;
            g.target = ids[size_t(owner[size_t(best_si)])];
            g.joint_d = best_len;
            g.joint_share = best_share;
            for (int k = 0; k < 3; ++k) {
                g.pos[k] += move[k];
                g.joint_p[k] = pts[size_t(best_si) * 3 + size_t(k)];
            }
            const int mk = mark_of[size_t(best_si)];
            if (mk >= 0) g.mark_chosen[mk] = true;
        }
    }

    // POINTING AT NOTHING AT ALL puts the ghost at arm's length in the
    // air, and if nothing joined it there it drops to the ground under
    // it. The air comes first on purpose: pointing past the edge of a
    // deck into empty sky is how a floor is carried out over nothing,
    // and dropping first would put the ghost on the grass four metres
    // below with no join in reach. Free placement keeps the air, which
    // is what free placement is for.
    if (nothing_hit && !g.snapped && a.mode != SnapMode::Free && ground_)
        g.pos[1] = ground_(g.pos[0], g.pos[2], g.pos[1] + 1.0f);
    // A SURFACE PIECE POINTED AT NOTHING still wants the ground under it,
    // and it is the only kind that wants it in FREE placement too: there
    // is no lattice to hold it in the air and nothing it could join.
    if (d.place == PieceDef::PlaceMode::Surface && nothing_hit && ground_)
        g.pos[1] = ground_(g.pos[0], g.pos[2], g.pos[1] + 1.0f);

    // --- 4. may it go there? ---------------------------------------------
    // NOTHING IS REFUSED FOR OVERLAPPING (decision 9c). A zero-thickness
    // skeleton means a wall standing on a floor sinks its 12 cm into the
    // slab and a beam resting on a post shares its top centimetres, so a
    // rule that forbade interpenetration would forbid the commonest
    // joins there are. Step 3 declines to CHOOSE a join that buries the
    // piece; that is a different question from whether a piece the
    // player has aimed may be put down, and free placement answers it
    // yes everywhere.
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

// ON WATER (a raft, ADR-023): where the aim meets STILL water, the bow
// pointing the way the player looks (and the wheel turning it), with at
// least `min_depth_m` of water under the hull's middle and its four
// corners -- the EDITED ground, so a channel dug from the sea is water --
// and the recipe's station in reach of the player and of the raft. No
// lattice and no join: a raft is never part of anything built.
Ghost Placement::solve_water(const Aim& a, const PieceDef& d) {
    Ghost g;
    g.type = a.type;
    const float quantum = kTurnStep * kPi / 180.0f;
    float head = 0.0f;
    if (std::fabs(a.dir[0]) > 1e-5f || std::fabs(a.dir[2]) > 1e-5f) head = std::atan2(a.dir[0], a.dir[2]);
    head = std::floor(head / quantum + 0.5f) * quantum;
    quat_yaw(head + float(a.turn) * quantum, g.rot);
    if (!have_sea_ || !ground_) { g.why = "no sea"; return g; }
    // The reach as a parameter along the eye's ray, as solve() turns it.
    float t_reach = a.reach;
    {
        const float v[3] = {a.hand[0] - a.eye[0], a.hand[1] - a.eye[1], a.hand[2] - a.eye[2]};
        const float along = dot3(v, a.dir);
        const float perp2 = dot3(v, v) - along * along;
        const float r2 = (a.reach + 4.0f) * (a.reach + 4.0f);
        if (perp2 < r2) {
            const float h = along + std::sqrt(r2 - perp2);
            if (h > 0.0f) t_reach = h;
        }
    }
    // Where the ray reaches sea level, if it does before the ground.
    float t_sea = -1.0f;
    if (a.dir[1] < -1e-4f) t_sea = (sea_level_ - a.eye[1]) / a.dir[1];
    float t_ground = 1e30f;
    if (a.has_ground) {
        const float v[3] = {a.ground[0] - a.eye[0], a.ground[1] - a.eye[1], a.ground[2] - a.eye[2]};
        t_ground = std::sqrt(dot3(v, v));
    }
    float t = t_sea;
    if (t < 0.0f || t > t_reach) {
        // Looking out over the water rather than down at it: the point at
        // arm's length, dropped onto the water.
        t = t_reach;
    }
    if (a.has_ground && t_ground < t && a.ground[1] > sea_level_) {
        for (int k = 0; k < 3; ++k) g.pos[k] = a.ground[k];
        g.why = "it must go in the water";
        return g;
    }
    for (int k = 0; k < 3; ++k) g.pos[k] = a.eye[k] + a.dir[k] * t;
    g.pos[1] = sea_level_;
    // Water under the middle and the four corners of the hull.
    const float sy = std::sin(head + float(a.turn) * quantum), cy = std::cos(head + float(a.turn) * quantum);
    const float hw = 0.5f * d.w, hl = 0.5f * d.h;
    const float pts[5][2] = {{0, 0}, {-hw, -hl}, {hw, -hl}, {-hw, hl}, {hw, hl}};
    for (int i = 0; i < 5; ++i) {
        // Model x is (cos, -sin) in the world and model z (sin, cos).
        const float wx = g.pos[0] + pts[i][0] * cy + pts[i][1] * sy;
        const float wz = g.pos[2] - pts[i][0] * sy + pts[i][1] * cy;
        const float gy = ground_(wx, wz, sea_level_ + 2.0f);
        if (gy > sea_level_ - d.vessel.min_depth_m) {
            g.why = gy > sea_level_ ? "it must go in the water" : "the water is too shallow there";
            return g;
        }
    }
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

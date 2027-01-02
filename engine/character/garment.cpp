#include "engine/character/garment.h"

#include "engine/character/proc_body.h"
#include "engine/hair/groom.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

namespace engine {

namespace {

using namespace proc;

const uint32_t kLeather = 15, kWool = 16;   // character.hlsl's classes
const float kSideZ = -0.030f;  // where front meets back, at the sides

float len(V3 a) { return std::sqrt(dot(a, a)); }
V3 mix(V3 a, V3 b, float t) { return a + (b - a) * t; }
V3 vec(const float p[3]) { return v3(p[0], p[1], p[2]); }

float smin(float a, float b, float k) {
    const float h = (std::max)(k - std::fabs(a - b), 0.0f) / k;
    return (std::min)(a, b) - h * h * k * 0.25f;
}

typedef std::map<int, float> Skin;

void set_skin(CharacterVertex& v, const Skin& s) {
    std::vector<std::pair<float, int> > o;
    for (const auto& k : s) if (k.second > 0.004f) o.push_back({k.second, k.first});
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

// The heights a garment is written in are the MALE body's: these joints of his, and
// the crown. On another body they are where its own are.
const char* const kMarks[] = {"ball_l", "foot_l", "calf_l", "thigh_l", "spine_01", "spine_03", "neck_01", "Head"};
const float kMarkY[] = {0.015f, 0.086f, 0.542f, 0.971f, 1.072f, 1.311f, 1.520f, 1.600f, 1.810f};
const int kMarkN = 9;

struct Maker {
    const GarmentShape g;
    const CharacterModel& body;
    CharacterModel& m;
    int row;
    hair::Sdf skin, soft;
    std::vector<uint32_t> verts;   // the body's skin, no eyes or hair
    int pelvis = 0, thigh[2] = {0, 0};
    float mark[kMarkN] = {};
    float kCell = 0.0105f;
    // FEET are cut a side at a time (+1 the left, on +X; 0 for anything else), on
    // a finer grid than would reach both.
    int   side = 0;
    float kNear = 0.022f, kStep = 0.007f;      // how wide the skin's weights are taken; the gradient's arm
    V3    foot, ball;                          // this side's joints
    float floor_ = 0.0f;                       // the lowest of the foot
    bool on_foot() const { return is(GarmentCut::Boots) || is(GarmentCut::Wraps); }

    static float along(const float* from, const float* to, float y) {
        int i = 0;
        while (i + 2 < kMarkN && y > from[i + 1]) ++i;
        return to[i] + (y - from[i]) * (to[i + 1] - to[i]) / (from[i + 1] - from[i]);
    }
    float his(float y) const { return along(mark, kMarkY, y); }    // this body's height, as the man's
    float mine(float y) const { return along(kMarkY, mark, y); }
    bool is(GarmentCut c) const { return g.cut == c; }

    // ---- the field -------------------------------------------------------
    void blur(float sigma) {
        // Three box passes an axis stand in for a gaussian.
        soft = skin;
        if (sigma < 0.4f * skin.cell) return;
        const int r = (std::max)(1, int(sigma / skin.cell + 0.5f));
        const int n[3] = {soft.nx, soft.ny, soft.nz}, st[3] = {1, soft.nx, soft.nx * soft.ny};
        std::vector<float> line;
        for (int pass = 0; pass < 3; ++pass)
            for (int a = 0; a < 3; ++a) {
                const int b = (a + 1) % 3, c = (a + 2) % 3;
                line.resize(size_t(n[a]));
                for (int j = 0; j < n[b]; ++j)
                    for (int k = 0; k < n[c]; ++k) {
                        float* d = &soft.d[size_t(j) * size_t(st[b]) + size_t(k) * size_t(st[c])];
                        float sum = 0.0f;
                        auto at = [&](int i) { return d[size_t(i < 0 ? 0 : (i >= n[a] ? n[a] - 1 : i)) * size_t(st[a])]; };
                        for (int i = -r; i <= r; ++i) sum += at(i);
                        for (int i = 0; i < n[a]; ++i) {
                            line[size_t(i)] = sum / float(2 * r + 1);
                            sum += at(i + r + 1) - at(i - r);
                        }
                        for (int i = 0; i < n[a]; ++i) d[size_t(i) * size_t(st[a])] = line[size_t(i)];
                    }
            }
    }
    static float cone(V3 p, V3 a, V3 b, float ra, float rb) {
        const V3 ab = b - a;
        const float t = clamp01(dot(p - a, ab) / dot(ab, ab));
        return len(p - (a + ab * t)) - lerpf(ra, rb, t);
    }
    static float egg(V3 q, V3 r) {
        const float k = len(v3(q.x / r.x, q.y / r.y, q.z / r.z)), k1 = len(v3(q.x / (r.x * r.x), q.y / (r.y * r.y), q.z / (r.z * r.z)));
        return k1 > 1e-5f ? k * (k - 1.0f) / k1 : -(std::min)(r.x, (std::min)(r.y, r.z));
    }
    // PADDED (quilt_m): channels run the way the cloth hangs -- down the body and
    // the legs, out along the sleeves -- fat between their stitching. `n` of them
    // round an axis, a whole number, so none is cut short where they meet.
    V3 arm = v3(0, 1.42f, -0.02f), knee = v3(0.1f, 0.5f, 0), ankle = v3(0.1f, 0.09f, 0);   // on +X, at the man's heights
    struct Quilt { float fat = 0.0f, line = 0.0f; };       // out of the cloth, metres; how near a line of stitching
    void channel(Quilt& k, float a, float b, float r, float here) const {
        if (here <= 0.0f) return;
        const float n = (std::max)(4.0f, std::floor(2.0f * kPi * r / g.quilt_m + 0.5f));
        const float s = std::sin(0.5f * n * std::atan2(a, b));
        k.fat += here * 0.30f * g.quilt_m * (std::sqrt(s * s + 0.02f) - 0.141f);
        k.line += here * smooth(0.42f, 0.05f, std::fabs(s));
    }
    Quilt quilt(V3 p) const {
        Quilt k;
        if (g.quilt_m <= 0.0f) return k;
        const float ax = std::fabs(p.x);
        if (is(GarmentCut::Hood)) channel(k, p.x, p.z + 0.035f, 0.115f, smooth(1.81f, 1.74f, p.y));
        if (is(GarmentCut::Trousers)) {
            const float* h = body.joints[size_t(thigh[0])].rest_p;
            const V3 hip = v3(std::fabs(h[0]), 0.93f, h[2]);
            const V3 c = p.y > knee.y ? mix(knee, hip, clamp01((p.y - knee.y) / (hip.y - knee.y))) : mix(ankle, knee, clamp01((p.y - ankle.y) / (knee.y - ankle.y)));
            channel(k, ax - c.x, p.z - c.z, 0.075f, smooth(0.83f, 0.76f, p.y));
            channel(k, p.x, p.z + 0.02f, 0.155f, smooth(0.88f, 0.95f, p.y));
        }
        if (is(GarmentCut::Tunic)) {
            // A plain yoke over the shoulders, where the two would cross.
            channel(k, p.x, p.z + 0.02f, 0.155f, smooth(0.205f, 0.175f, ax) * smooth(1.47f, 1.40f, p.y) * (1.0f - 0.85f * belt_near(p.y)));
            channel(k, p.y - arm.y, p.z - arm.z, 0.060f, smooth(0.215f, 0.245f, ax));
        }
        return k;
    }
    float trousers(V3 p, const float q[3]) const {
        // Close at the hips, where a tunic goes over them; bagging at the knee,
        // and either loose at the ankle or drawn in under the cords.
        float e = g.ease_m * lerpf(1.0f, 0.55f, smooth(0.66f, 0.80f, p.y));
        e += g.flare_m * smooth(0.50f, 0.16f, p.y);
        const float bound = g.bind_m > 0.0f ? smooth(g.bind_m + 0.05f, g.bind_m - 0.01f, p.y) : 0.0f;
        const float ruck = (std::max)(smooth(0.16f, 0.03f, std::fabs(p.y - 0.56f)), smooth(0.34f, 0.16f, p.y));
        const float s = p.x > 0.0f ? 0.0f : 17.0f;
        const float f1 = vnoise(v3(p.x * 11.0f + s, p.y * 30.0f, p.z * 11.0f)) - 0.5f;
        const float f2 = vnoise(v3(p.x * 15.0f + s, p.y * 7.0f + 4.0f, p.z * 15.0f)) - 0.5f;
        e += g.fold_m * (f1 * 1.6f * ruck + 0.8f * f2) * lerpf(1.0f, 0.35f, smooth(0.75f, 0.9f, p.y));
        // Bound, it bags over each turn of the cord.
        e = lerpf(e, 0.55f * e + 0.003f * (vnoise(v3(p.x * 26.0f, p.y * 26.0f, p.z * 26.0f)) - 0.3f), bound);
        e += quilt(p).fat;
        const float d = smin(soft.at(q) - e, skin.at(q) - 0.4f * e, 0.012f);
        // THE FORK. The thighs are 2 cm apart under the body and the blur fills
        // that half way to the knee, so between them the cloth is cut to the
        // skin, and the legs are two from just below it (the man's is at 0.89).
        const float ax = std::fabs(p.x);
        // Further out as the thighs part, and eased away towards the knee.
        const float below = clamp01((0.86f - p.y) / 0.40f), out = 0.055f * below;
        const float in = smooth(0.105f + out, 0.035f + out, ax) * smooth(0.905f, 0.855f, p.y) * smooth(0.40f, 0.62f, p.y);
        if (in <= 0.0f) return d;
        const float inner = lerpf(d, (std::max)(d, skin.at(q) - lerpf(0.0045f, 0.8f * e, below)), in);
        return (std::max)(inner, (std::min)(0.004f, 0.862f - p.y) - ax);
    }
    float cap(V3 p, const float q[3]) const {
        const float f = vnoise(v3(p.x * 19.0f, p.y * 19.0f, p.z * 19.0f)) - 0.5f;
        const float e = g.ease_m + g.fold_m * f;
        return smin(soft.at(q) - e, skin.at(q) - 0.6f * e, 0.012f);
    }
    float hood(V3 p, const float q[3]) const {
        const float down = smooth(1.60f, 1.50f, p.y);
        const float f1 = vnoise(v3(p.x * 17.0f, p.y * 6.0f, p.z * 17.0f)) - 0.5f;
        const float f2 = vnoise(v3(p.x * 9.0f + 7.0f, p.y * 24.0f, p.z * 9.0f)) - 0.5f;
        // Slack round the neck, in rolls; hanging below it.
        const float e = g.ease_m + g.fold_m * (1.4f * f1 * down + 2.0f * f2 * smooth(0.10f, 0.02f, std::fabs(p.y - 1.56f))) + quilt(p).fat;
        float d = smin(soft.at(q) - e, egg(p - v3(0, 1.700f, 0.000f), v3(0.108f, 0.128f, 0.128f)) - (e - g.ease_m), 0.03f);
        d = smin(d, cone(p, v3(0, 1.655f, -0.030f), v3(0, 1.500f, -0.040f), 0.094f, 0.118f) - (e - g.ease_m), 0.055f);
        return smin(d, cone(p, v3(0, 1.760f, -0.060f), v3(0, 1.800f, -0.142f), 0.070f, 0.022f), 0.05f);
    }
    // The foot without its sole. `y` the man's height.
    float upper(V3 p, float y, const float q[3]) const {
        float e = g.ease_m + g.flare_m * smooth(g.hem_m - 0.13f, g.hem_m, y);
        // Creased round the ankle, where it bends.
        const float f = vnoise(v3(p.x * 13.0f + float(side), y * 40.0f, p.z * 13.0f)) - 0.5f;
        e += g.fold_m * 1.6f * f * smooth(0.055f, 0.09f, y) * smooth(0.26f, 0.14f, y);
        if (is(GarmentCut::Wraps)) e += winding(p);
        float d = smin(soft.at(q) - e, skin.at(q) - 0.4f * e, 0.010f);
        // Round the toes, together.
        const V3 t = p - v3(ball.x + float(side) * 0.010f, floor_ + 0.027f, ball.z + 0.022f);
        d = smin(d, egg(t, is(GarmentCut::Boots) ? v3(0.053f, 0.031f, 0.056f) : v3(0.048f, 0.024f, 0.049f)) - (e - g.ease_m), 0.018f);
        // Straight from the shin to the instep.
        if (is(GarmentCut::Boots)) d = smin(d, cone(p, v3(foot.x, foot.y + 0.085f, foot.z + 0.012f), v3(ball.x, ball.y + 0.018f, ball.z - 0.020f), 0.040f, 0.030f), 0.020f);
        return d;
    }
    // Strips wound over the foot and up the ankle, each lying on the last.
    float winding(V3 p) const {
        const V3 heel = v3(foot.x, foot.y - 0.030f, foot.z + 0.030f);
        const V3 a = p - heel;
        const bool leg = p.y - heel.y > (p.z - heel.z) * 0.75f;
        const float along = leg ? a.y : -a.z * 0.75f;
        const float turn = (leg ? std::atan2(p.x - foot.x, p.z - foot.z) : std::atan2(p.x - ball.x, p.y - 0.035f)) * float(side) / (2.0f * kPi);
        float s = along / (0.034f + 0.25f * g.quilt_m) + turn;
        s -= std::floor(s);
        return (0.0055f + 0.12f * g.quilt_m) * (s < 0.22f ? smooth(0.0f, 0.22f, s) : 1.0f - 0.85f * (s - 0.22f) / 0.78f);
    }
    float footprint(V3 p) const {          // out from the foot's outline, on the level
        p.y = floor_ + 0.020f;
        const float q[3] = {p.x, p.y, p.z};
        return upper(p, his(p.y), q) - 0.0035f;
    }
    float shoe(V3 p, const float q[3]) const {
        const float d = upper(p, his(p.y), q);
        if (g.sole_m <= 0.0f) return (std::max)(d, floor_ - 0.002f - p.y);
        // Flat under it, on a slab a little wider than the foot, thinner at the arch.
        const float body_ = (std::max)(d, floor_ - p.y);
        const float waist = 0.4f * g.sole_m * smooth(0.034f, 0.010f, std::fabs(p.z - (0.45f * foot.z + 0.55f * ball.z)));
        const float slab = (std::max)(footprint(p), (std::max)(p.y - (floor_ + 0.005f), floor_ - g.sole_m + waist - p.y));
        return (std::min)(body_, slab);
    }
    float belt_near(float y) const { return g.belt_y > 0.0f ? smooth(0.085f, 0.0f, std::fabs(y - g.belt_y)) : 0.0f; }

    float field(V3 p) const {
        const float q[3] = {p.x, p.y, p.z};
        if (on_foot()) return shoe(p, q);
        p.y = his(p.y);
        if (is(GarmentCut::Trousers)) return trousers(p, q);
        if (is(GarmentCut::Cap)) return cap(p, q);
        if (is(GarmentCut::Hood)) return hood(p, q);
        const float ax = std::fabs(p.x), tied = belt_near(p.y);
        float e = g.ease_m * lerpf(1.0f, 0.25f, tied);
        // It bags over the belt, and hangs from the chest to there: a waist is
        // where a shirt touches a man least.
        if (g.belt_y > 0.0f) e += 0.9f * g.ease_m * smooth(0.0f, 0.075f, p.y - g.belt_y - 0.5f * g.belt_h) * smooth(1.36f, 1.18f, p.y);
        e += 0.06f * smooth(0.24f, g.sleeve_m + 0.02f, ax) * (std::max)(g.sleeve_m - 0.24f, 0.0f);
        // Creases run down it, and gather either side of the belt.
        const float f1 = vnoise(v3(p.x * 24.0f + 5.0f, p.y * 4.5f, p.z * 24.0f)) - 0.5f;
        const float f2 = vnoise(v3(p.x * 13.0f, p.y * 11.0f + 3.0f, p.z * 13.0f)) - 0.5f;
        const float gather = g.belt_y > 0.0f ? smooth(0.16f, 0.03f, std::fabs(p.y - g.belt_y)) : 0.0f;
        const float hang = smooth(1.0f, 0.85f, p.y);
        e += g.fold_m * (f1 * lerpf(0.5f, 1.7f, (std::max)(gather, 0.7f * hang)) + 0.8f * f2) * (1.0f - 0.8f * tied) + quilt(p).fat;
        float d = smin(soft.at(q) - e, skin.at(q) - 0.35f * e, 0.014f);
        if (p.y < 1.06f) {
            // The skirt: an oval round both thighs, closing on the hips.
            const float t = clamp01((1.0f - p.y) / (std::max)(1.0f - g.hem_m, 0.05f));
            const float rx = 0.176f + (g.flare_m + 0.012f) * t, rz = 0.112f + (g.flare_m + 0.010f) * t;
            const float zc = -0.022f, x = p.x / rx, z = (p.z - zc) / rz;
            const float k = std::sqrt(x * x + z * z);
            const float k1 = std::sqrt(x * x / (rx * rx) + z * z / (rz * rz));
            float tube = (k1 > 1e-5f ? k * (k - 1.0f) / k1 : -rz) - (e - g.ease_m) * 1.6f;
            tube = (std::max)(tube, p.y - 0.985f);
            d = smin(d, tube, 0.05f);
        }
        return d;
    }
    V3 grad(V3 p, float e = 0.0f) const {
        if (e <= 0.0f) e = kStep;
        return norm(v3(field(p + v3(e, 0, 0)) - field(p - v3(e, 0, 0)), field(p + v3(0, e, 0)) - field(p - v3(0, e, 0)),
                       field(p + v3(0, 0, e)) - field(p - v3(0, 0, e))));
    }

    // ---- the cut: how far inside every edge a point is, metres ----------
    float neck_front() const { return 1.468f - g.neck_m; }   // where the opening starts
    float open_half(float y) const {
        const float t = clamp01((neck_front() - y) / (std::max)(g.open_m, 0.01f));
        return lerpf(0.019f, 0.004f, t);
    }
    float brow(V3 p) const { return p.y - (g.hem_m + 0.30f * (p.z - 0.085f)); }   // over a cap's edge
    static constexpr float kFlapZ = -0.012f, kFlapHalf = 0.034f, kFlapFoot = 1.638f;
    static constexpr float kGapY = 1.702f, kGapX = 0.070f, kGapH = 0.094f;
    float cut(V3 p) const {
        if (side && p.x * float(side) < 0.0f) return -1.0f;
        p.y = his(p.y);
        const float ax = std::fabs(p.x);
        if (on_foot()) return g.hem_m + 0.10f * (p.z - foot.z) - p.y;      // higher in front
        if (is(GarmentCut::Trousers)) return (std::min)(1.088f - p.y, p.y - g.hem_m);
        if (is(GarmentCut::Cap)) {
            // Down over the ears in a rounded flap.
            const V3 f = v3(0, (std::max)(kFlapFoot + kFlapHalf - p.y, 0.0f), p.z - kFlapZ);
            const float flap = ax > 0.045f ? kFlapHalf - std::sqrt(f.y * f.y + f.z * f.z) : -1.0f;
            return (std::max)(brow(p), flap);
        }
        if (is(GarmentCut::Hood)) {
            const float x = p.x / kGapX, y = (p.y - kGapY) / kGapH, k = std::sqrt(x * x + y * y);
            const float k1 = std::sqrt(x * x / (kGapX * kGapX) + y * y / (kGapH * kGapH));
            const float o = p.z > 0.0f ? (k1 > 1e-4f ? k * (k - 1.0f) / k1 : -kGapX) : 1.0f;
            const float z = p.z + 0.035f;
            return (std::min)(o, (std::min)(p.y - g.hem_m, 0.205f - std::sqrt(p.x * p.x + 1.25f * z * z)));
        }
        float c = (std::min)(p.y - g.hem_m, g.sleeve_m - ax);
        // The neck: an egg out of it, tipped forward, and all above.
        {
            const V3 q = p - v3(0, 1.548f - 0.30f * (p.z + 0.03f), -0.032f), r = v3(0.092f + g.neck_m, 0.052f + g.neck_m, 0.098f + g.neck_m);
            const V3 a = v3(q.x / r.x, q.y / r.y, q.z / r.z);
            const float k = len(a), k1 = len(v3(a.x / r.x, a.y / r.y, a.z / r.z));
            float n = k1 > 1e-5f ? k * (k - 1.0f) / k1 : -0.05f;
            if (q.y > 0.0f) n = (std::min)(n, std::sqrt(q.x * q.x + q.z * q.z) - 0.092f - g.neck_m);
            c = (std::min)(c, n);
            c = (std::min)(c, 1.60f - 1.5f * g.neck_m - p.y);
        }
        if (g.open_m > 0.0f && p.z > 0.0f && p.y > neck_front() - g.open_m - 0.05f) {
            const float under = neck_front() - g.open_m - p.y;   // below its foot
            const float o = under > 0.0f ? std::sqrt(p.x * p.x + under * under) - 0.004f : ax - open_half(p.y);
            c = (std::min)(c, o);
        }
        if (g.slit_m > 0.0f && ax > 0.08f && p.y < g.hem_m + g.slit_m + 0.05f) {
            const float over = p.y - (g.hem_m + g.slit_m);
            const float z = std::fabs(p.z - kSideZ);
            const float w = 0.002f + 0.012f * clamp01(-over / g.slit_m);
            c = (std::min)(c, over > 0.0f ? std::sqrt(z * z + over * over) - 0.002f : z - w);
        }
        return c;
    }

    // ---- the skin it lies over ------------------------------------------
    std::unordered_map<int, std::vector<uint32_t> > near_;
    static int key(int x, int y, int z) { return (x + 512) | ((y + 512) << 10) | ((z + 512) << 20); }
    void index() {
        for (uint32_t i : verts) {
            const float* p = body.vertices[i].pos;
            near_[key(int(std::floor(p[0] / 0.05f)), int(std::floor(p[1] / 0.05f)), int(std::floor(p[2] / 0.05f)))].push_back(i);
        }
    }
    Skin skin_at(V3 p) const {
        Skin s;
        float sum = 0.0f;
        const int c[3] = {int(std::floor(p.x / 0.05f)), int(std::floor(p.y / 0.05f)), int(std::floor(p.z / 0.05f))};
        float best = 1e9f;
        std::vector<std::pair<float, uint32_t> > got;
        for (int x = -2; x <= 2; ++x) for (int y = -2; y <= 2; ++y) for (int z = -2; z <= 2; ++z) {
            const auto it = near_.find(key(c[0] + x, c[1] + y, c[2] + z));
            if (it == near_.end()) continue;
            for (uint32_t i : it->second) {
                const float d = len(vec(body.vertices[i].pos) - p);
                best = (std::min)(best, d);
                got.push_back({d, i});
            }
        }
        // A trouser leg goes with its own thigh: the other is 2 cm off under the
        // fork, and shared between them the cloth was drawn out to it in a stride.
        const float other = is(GarmentCut::Trousers) ? smooth(0.845f, 0.900f, his(p.y)) : 1.0f;
        for (const auto& k : got) {
            const float x = (k.first - best) / kNear;
            if (x > 3.0f) continue;
            const float w = std::exp(-x * x) * (body.vertices[k.second].pos[0] * p.x < 0.0f ? other : 1.0f);
            const CharacterVertex& v = body.vertices[k.second];
            for (int j = 0; j < 4; ++j) if (v.weights[j]) s[v.joints[j]] += w * float(v.weights[j]) / 255.0f;
            sum += w;
        }
        if (sum <= 0.0f) { s[pelvis] = 1.0f; sum = 1.0f; }
        for (auto& k : s) k.second /= sum;
        // What hangs goes with the hips and, lower, the thighs: of the legs'
        // own skin it would be torn down the middle.
        p.y = his(p.y);
        const float hang = is(GarmentCut::Tunic) ? smooth(0.955f, 0.86f, p.y) : 0.0f;
        if (hang > 0.0f && std::fabs(p.x) < 0.3f) {
            for (auto& k : s) k.second *= 1.0f - hang;
            const float leg = smooth(0.99f, 0.87f, p.y), l = smooth(-0.075f, 0.075f, p.x);
            s[pelvis] += hang * (1.0f - leg);
            s[thigh[0]] += hang * leg * l;
            s[thigh[1]] += hang * leg * (1.0f - l);
        }
        return s;
    }

    // ---- vertices --------------------------------------------------------
    // uv.x: how far in from the nearest edge, metres (1 for none). uv.y: the
    // scan's row and, under the point, how open it stands to the sky.
    uint32_t add(V3 p, V3 n, const float srgb[3], float edge, float open, const Skin& s) {
        CharacterVertex v = {};
        v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z;
        v.nrm[0] = n.x; v.nrm[1] = n.y; v.nrm[2] = n.z;
        v.uv[0] = edge;
        v.uv[1] = float(row) + 0.98f * clamp01(open);
        v.material = pack(g.wool ? kWool : kLeather, srgb);
        set_skin(v, s);
        m.vertices.push_back(v);
        return uint32_t(m.vertices.size() - 1);
    }
    void tri(uint32_t a, uint32_t b, uint32_t c) {
        if (a == b || b == c || a == c) return;
        // Counter-clockwise from outside, by the normals.
        const V3 A = vec(m.vertices[a].pos), B = vec(m.vertices[b].pos), C = vec(m.vertices[c].pos);
        const V3 n = vec(m.vertices[a].nrm) + vec(m.vertices[b].nrm) + vec(m.vertices[c].nrm);
        if (dot(cross(B - A, C - A), n) < 0.0f) std::swap(b, c);
        m.indices.insert(m.indices.end(), {a, b, c});
    }
    float open_at(V3 p, V3 n) const {
        float o = 1.0f;
        for (int k = 1; k <= 3; ++k) {
            const float d = 0.013f * float(k * k);
            o = (std::min)(o, 0.25f + 0.85f * clamp01(field(p + n * d) / d));
        }
        if (g.belt_y > 0.0f) {
            const float hy = his(p.y), under = (g.belt_y - 0.5f * g.belt_h) - hy, over = hy - (g.belt_y + 0.5f * g.belt_h);
            const float d = (std::max)(under, over);
            o *= 1.0f - 0.6f * smooth(under > over ? 0.030f : 0.012f, 0.0f, d);
        }
        return o;
    }

    // A thong: a thin tube through the points.
    void cord(const std::vector<V3>& path, float r, const float srgb[3], const Skin* fixed = nullptr) {
        const int sides = 5;
        std::vector<uint32_t> last;
        V3 side = v3(0, 0, 0);
        const float tone = 0.85f + 0.3f * hash3(int(path[0].x * 900.0f), int(path[0].y * 900.0f), int(path[0].z * 900.0f));
        const float c[3] = {clamp01(srgb[0] * tone), clamp01(srgb[1] * tone), clamp01(srgb[2] * tone)};
        for (size_t i = 0; i < path.size(); ++i) {
            const V3 t = norm(path[(std::min)(i + 1, path.size() - 1)] - path[i ? i - 1 : 0]);
            if (i == 0) side = norm(cross(t, std::fabs(t.y) < 0.9f ? v3(0, 1, 0) : v3(1, 0, 0)));
            side = norm(side - t * dot(side, t));
            const V3 up = cross(t, side);
            const Skin s = fixed ? *fixed : skin_at(path[i]);
            const float rr = (i == 0 || i + 1 == path.size()) ? 0.6f * r : r;
            std::vector<uint32_t> ring;
            for (int k = 0; k < sides; ++k) {
                const float a = 2.0f * kPi * float(k) / float(sides);
                const V3 n = side * std::cos(a) + up * std::sin(a);
                ring.push_back(add(path[i] + n * rr, n, c, 1.0f, 0.85f, s));
            }
            for (int k = 0; !last.empty() && k < sides; ++k) {
                const int j = (k + 1) % sides;
                tri(last[size_t(k)], last[size_t(j)], ring[size_t(j)]);
                tri(last[size_t(k)], ring[size_t(j)], ring[size_t(k)]);
            }
            last = ring;
        }
    }
    // On the cloth, `off` out of it.
    V3 onto(V3 p, float off) const {
        for (int k = 0; k < 4; ++k) p = p - grad(p) * (field(p) - off);
        return p;
    }

    // ---- the cloth: surface nets, cut, its edges rolled -----------------
    void cloth() {
        const float h = kCell, X = g.sleeve_m + 3.0f * h;
        V3 lo = v3(-X, mine(g.hem_m) - 3.0f * h, -0.30f), hi = v3(X, mine(1.62f), 0.27f);
        if (is(GarmentCut::Trousers)) { lo.x = -0.31f; hi = v3(0.31f, mine(1.088f) + 3.0f * h, 0.20f); }
        if (is(GarmentCut::Cap)) { lo = v3(-0.15f, mine(kFlapFoot) - 3.0f * h, -0.18f); hi = v3(0.15f, mine(1.90f), 0.17f); }
        if (is(GarmentCut::Hood)) { lo.x = -0.25f; lo.z = -0.26f; hi = v3(0.25f, mine(1.90f), 0.21f); }
        if (side) {
            const V3 a = v3(foot.x * float(side) - 0.085f, floor_ - g.sole_m, foot.z - 0.090f);
            const V3 b = v3(foot.x * float(side) + 0.110f, mine(g.hem_m + 0.02f), ball.z + 0.105f);
            lo = v3(side > 0 ? a.x : -b.x, a.y, a.z) - v3(1, 1, 1) * (3.0f * h);
            hi = v3(side > 0 ? b.x : -a.x, b.y, b.z) + v3(1, 1, 1) * (3.0f * h);
        }
        const int nx = int((hi.x - lo.x) / h) + 1, ny = int((hi.y - lo.y) / h) + 1, nz = int((hi.z - lo.z) / h) + 1;
        std::vector<float> d(size_t(nx) * size_t(ny) * size_t(nz));
        auto id = [&](int x, int y, int z) { return (size_t(z) * size_t(ny) + size_t(y)) * size_t(nx) + size_t(x); };
        for (int z = 0; z < nz; ++z)
            for (int y = 0; y < ny; ++y)
                for (int x = 0; x < nx; ++x) d[id(x, y, z)] = field(lo + v3(float(x), float(y), float(z)) * h);
        struct P { V3 p, n; float c; };
        std::vector<P> pts;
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
                            s = s + mix(v3(float(a & 1), float((a >> 1) & 1), float(a >> 2)),
                                        v3(float(o & 1), float((o >> 1) & 1), float(o >> 2)), t);
                            ++n;
                        }
                    V3 p = lo + (v3(float(x), float(y), float(z)) + s * (1.0f / float(n))) * h;
                    p = p - grad(p) * field(p);
                    cell[id(x, y, z)] = int(pts.size());
                    pts.push_back({p, grad(p), cut(p)});
                }
        std::vector<std::array<int, 3> > tris;
        for (int z = 1; z + 1 < nz; ++z)
            for (int y = 1; y + 1 < ny; ++y)
                for (int x = 1; x + 1 < nx; ++x)
                    for (int a = 0; a < 3; ++a) {
                        const int o[3] = {a == 0, a == 1, a == 2};
                        if ((d[id(x, y, z)] < 0.0f) == (d[id(x + o[0], y + o[1], z + o[2])] < 0.0f)) continue;
                        const int u[3] = {a == 1, a == 2, a == 0}, w[3] = {a == 2, a == 0, a == 1};
                        const int q[4] = {cell[id(x, y, z)], cell[id(x - u[0], y - u[1], z - u[2])],
                                          cell[id(x - u[0] - w[0], y - u[1] - w[1], z - u[2] - w[2])],
                                          cell[id(x - w[0], y - w[1], z - w[2])]};
                        if (q[0] < 0 || q[1] < 0 || q[2] < 0 || q[3] < 0) continue;
                        tris.push_back({q[0], q[1], q[2]});
                        tris.push_back({q[0], q[2], q[3]});
                    }
        // A vertex almost on the cut is moved onto it: no slivers.
        for (P& p : pts)
            if (std::fabs(p.c) < 0.22f * h) {
                const float e = 0.002f;
                const V3 gc = v3(cut(p.p + v3(e, 0, 0)) - cut(p.p - v3(e, 0, 0)), cut(p.p + v3(0, e, 0)) - cut(p.p - v3(0, e, 0)),
                                 cut(p.p + v3(0, 0, e)) - cut(p.p - v3(0, 0, e))) * (0.5f / e);
                V3 t = gc - p.n * dot(gc, p.n);
                const float l2 = dot(t, t);
                if (l2 > 0.04f) p.p = p.p - t * (p.c / l2);
                p.c = 0.0f;
            }
        std::map<std::pair<int, int>, int> split;
        std::vector<std::array<int, 3> > kept;
        auto at = [&](int a, int b) {
            const std::pair<int, int> k(std::min(a, b), std::max(a, b));
            const auto it = split.find(k);
            if (it != split.end()) return it->second;
            const float t = pts[size_t(k.first)].c / (pts[size_t(k.first)].c - pts[size_t(k.second)].c);
            const P &A = pts[size_t(k.first)], &B = pts[size_t(k.second)];
            pts.push_back({mix(A.p, B.p, t), norm(mix(A.n, B.n, t)), 0.0f});
            return split[k] = int(pts.size()) - 1;
        };
        for (const auto& T : tris) {
            std::vector<int> poly;
            for (int k = 0; k < 3; ++k) {
                const int a = T[size_t(k)], b = T[size_t((k + 1) % 3)];
                const float ca = pts[size_t(a)].c, cb = pts[size_t(b)].c;
                if (ca >= 0.0f) poly.push_back(a);
                if ((ca > 0.0f && cb < 0.0f) || (ca < 0.0f && cb > 0.0f)) poly.push_back(at(a, b));
            }
            for (size_t k = 2; k < poly.size(); ++k) kept.push_back({poly[0], poly[k - 1], poly[k]});
        }
        // The largest piece alone.
        std::vector<int> up(pts.size());
        for (size_t i = 0; i < up.size(); ++i) up[i] = int(i);
        auto root = [&](int a) { while (up[size_t(a)] != a) a = up[size_t(a)] = up[size_t(up[size_t(a)])]; return a; };
        for (const auto& T : kept) { up[size_t(root(T[1]))] = root(T[0]); up[size_t(root(T[2]))] = root(T[0]); }
        std::map<int, int> count;
        for (const auto& T : kept) ++count[root(T[0])];
        int big = -1, most = 0;
        for (const auto& k : count) if (k.second > most) { most = k.second; big = k.first; }
        std::vector<int> to(pts.size(), -1);
        std::map<std::pair<int, int>, int> once;
        for (const auto& T : kept) {
            if (root(T[0]) != big) continue;
            for (int k = 0; k < 3; ++k) {
                const int i = T[size_t(k)];
                if (to[size_t(i)] < 0) {
                    const P& p = pts[size_t(i)];
                    // A line of stitching is creased as the cloth is behind a hem's
                    // (cloth_surface, by uv.x), and sees less sky.
                    const float line = quilt(v3(p.p.x, his(p.p.y), p.p.z)).line;
                    float edge = (std::max)(p.c, 0.0f);
                    if (line > 0.0f) edge = (std::min)(edge, 0.0125f + 0.03f * (1.0f - line));
                    to[size_t(i)] = int(add(p.p, p.n, g.sole_m > 0.0f && p.p.y < floor_ + 0.0052f ? g.belt : g.colour, edge, open_at(p.p, p.n) * (1.0f - 0.45f * line), skin_at(p.p)));
                }
                const int j = T[size_t((k + 1) % 3)];
                ++once[std::make_pair(std::min(i, j), std::max(i, j))];
            }
            tri(uint32_t(to[size_t(T[0])]), uint32_t(to[size_t(T[1])]), uint32_t(to[size_t(T[2])]));
        }
        // THE EDGES: walked in loops, rolled under, and whip-stitched.
        std::map<int, std::vector<int> > next;
        for (const auto& e : once) if (e.second == 1) { next[e.first.first].push_back(e.first.second); next[e.first.second].push_back(e.first.first); }
        // By EDGE, each once: where two edges touch at a point, a walk by points
        // stopped short there and closed itself straight across the inside.
        std::map<std::pair<int, int>, bool> used;
        auto way = [](int a, int b) { return std::make_pair(std::min(a, b), std::max(a, b)); };
        for (const auto& s : next) for (int start : s.second) {
            if (used[way(s.first, start)]) continue;
            std::vector<int> loop(1, s.first);
            used[way(s.first, start)] = true;
            for (int at = start; at != s.first;) {
                loop.push_back(at);
                int go = -1;
                for (int b : next[at]) if (!used[way(at, b)]) { go = b; break; }
                if (go < 0) { loop.clear(); break; }
                used[way(at, go)] = true;
                at = go;
            }
            if (loop.size() < 8) continue;
            ++loops;
            hem(loop, [&](int i) { return pts[size_t(i)].p; }, [&](int i) { return pts[size_t(i)].n; });
        }
    }
    int loops = 0, stitches = 0;

    template <class PF, class NF>
    void hem(const std::vector<int>& loop, PF pos, NF nrm) {
        const size_t n = loop.size();
        std::vector<V3> p(n), out(n), nn(n);
        for (size_t i = 0; i < n; ++i) { p[i] = pos(loop[i]); nn[i] = nrm(loop[i]); }
        for (size_t i = 0; i < n; ++i) {
            const V3 t = norm(p[(i + 2) % n] - p[(i + n - 2) % n]);
            V3 o = norm(cross(t, nn[i]));
            if (cut(p[i] + o * 0.004f) > cut(p[i] - o * 0.004f)) o = o * -1.0f;
            out[i] = o;
        }
        const float t = g.thick_m;
        // Out, normal: along `o`, along the cloth's normal.
        const float prof[5][4] = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.42f, -0.15f, 0.7f, 0.7f}, {0.5f, -0.5f, 1.0f, 0.0f},
                                  {0.0f, -1.0f, 0.0f, -1.0f}, {-0.030f / t, -1.15f, 0.0f, -1.0f}};
        std::vector<uint32_t> ring[5];
        for (size_t i = 0; i < n; ++i) {
            const Skin s = skin_at(p[i]);
            for (int k = 0; k < 5; ++k) {
                V3 at = p[i] + out[i] * (prof[k][0] * t) + nn[i] * (prof[k][1] * t);
                // The lining behind follows the cloth: straight down from the
                // edge it came out through a waist that draws in below it.
                if (k == 4) {
                    const float over = field(at) + 0.8f * t;
                    if (over > 0.0f) at = at - grad(at) * over;
                }
                ring[k].push_back(add(at,
                                      norm(out[i] * prof[k][2] + nn[i] * prof[k][3]), g.colour, k == 4 ? 0.03f : 0.0f,
                                      k == 4 ? 0.1f : (k == 3 ? 0.4f : 0.8f), s));
            }
        }
        for (size_t i = 0; i < n; ++i) {
            const size_t j = (i + 1) % n;
            for (int k = 0; k < 4; ++k) {
                tri(ring[k][i], ring[k][j], ring[k + 1][j]);
                tri(ring[k][i], ring[k + 1][j], ring[k + 1][i]);
            }
        }
        // Whip stitches, one every couple of centimetres round the loop.
        float total = 0.0f;
        for (size_t i = 0; i < n; ++i) total += len(p[(i + 1) % n] - p[i]);
        const int want = (std::max)(1, int(total / 0.021f));
        const float each = total / float(want);
        float at = 0.0f, due = 0.0f;
        for (size_t i = 0; i < n; ++i) {
            const V3 step = p[(i + 1) % n] - p[i];
            const float l = len(step);
            while (due < at + l && l > 1e-6f) {
                const float f = (due - at) / l;
                const V3 q = p[i] + step * f, o = norm(mix(out[i], out[(i + 1) % n], f)), c = norm(mix(nn[i], nn[(i + 1) % n], f));
                const V3 lean = norm(step) * 0.0045f;
                cord({q - o * 0.0125f - lean - c * 0.0015f, q - o * 0.0105f - lean * 0.9f + c * 0.0013f, q - o * 0.004f + c * 0.0016f,
                      q + o * (0.5f * t + 0.001f) + lean * 0.5f - c * (0.4f * t), q - o * 0.004f + lean - c * (t + 0.0015f)},
                     0.0015f, g.cord);
                ++stitches;
                due += each;
            }
            at += l;
        }
    }

    // Front to back at the sides, crossed.
    void side_seams() {
        const float top = mine(1.325f), foot = mine(g.hem_m + g.slit_m) + 0.012f;
        for (int s = -1; s <= 1; s += 2)
            for (float y = foot; y < top; y += 0.021f) {
                if (g.belt_y > 0.0f && std::fabs(his(y) + 0.007f - g.belt_y) < 0.5f * g.belt_h + 0.010f) continue;
                for (int k = 0; k < 2; ++k) {
                    std::vector<V3> path;
                    for (int i = 0; i <= 4; ++i) {
                        const float f = float(i) / 4.0f;
                        const float z = kSideZ + lerpf(-0.009f, 0.009f, f);
                        // In from the side, level: `onto` alone slides up into the armpit.
                        const float yy = y + (k ? 0.013f * f : 0.013f * (1.0f - f));
                        float x0 = 0.10f, x1 = 0.24f;
                        for (int b = 0; b < 14; ++b) { const float x = 0.5f * (x0 + x1); (field(v3(float(s) * x, yy, z)) < 0.0f ? x0 : x1) = x; }
                        path.push_back(v3(float(s) * (x0 + (i == 0 || i == 4 ? -0.001f : 0.0014f + 0.0008f * float(k))), yy, z));
                    }
                    cord(path, 0.0015f, g.cord);
                    ++stitches;
                }
            }
    }

    // A crossed stitch every so often along a line laid on the cloth.
    void seam(const std::vector<V3>& line, float each) {
        float due = 0.5f * each, at = 0.0f;
        for (size_t i = 0; i + 1 < line.size(); ++i) {
            const V3 step = line[i + 1] - line[i];
            const float l = len(step);
            for (; due < at + l && l > 1e-6f; due += each) {
                const V3 q = line[i] + step * ((due - at) / l), t = norm(step), n = grad(q), x = norm(cross(t, n));
                for (int k = -1; k <= 1; k += 2) {
                    const V3 a = x * 0.009f + t * (0.0055f * float(k));
                    cord({onto(q - a, -0.001f), onto(q - a * 0.6f, 0.0014f), onto(q, 0.0018f + 0.0004f * float(k)), onto(q + a * 0.6f, 0.0014f), onto(q + a, -0.001f)}, 0.0015f, g.cord);
                    ++stitches;
                }
            }
            at += l;
        }
    }
    // Out from an axis to the cloth, by halves.
    V3 from_axis(V3 a, V3 dir, float far_, float off) const {
        float r0 = 0.01f, r1 = far_;
        for (int b = 0; b < 16; ++b) { const float r = 0.5f * (r0 + r1); (field(a + dir * r) < off ? r0 : r1) = r; }
        return a + dir * r0;
    }
    V3 leg_axis(float s, float y) const {   // y the man's
        const float t = clamp01((y - 0.10f) / 0.42f);
        return v3(s * lerpf(0.121f, 0.123f, t), mine(y), lerpf(-0.084f, -0.052f, t));
    }
    void legs_trim() {
        for (int s = -1; s <= 1; s += 2) {
            const float side = float(s);
            if (!g.wool) {
                std::vector<V3> line;
                for (float y = g.hem_m + 0.02f; y < 1.07f; y += 0.012f) {
                    const float z = lerpf(-0.080f, -0.030f, clamp01((y - 0.1f) / 0.75f));
                    line.push_back(from_axis(v3(side * 0.125f, mine(y), z), v3(side, 0, 0), 0.14f, 0.0f));
                }
                seam(line, 0.026f);
            }
            // CROSSED CORDS, two of them wound opposite ways, and tied off at the top.
            if (g.bind_m > 0.0f) {
                const float from = g.hem_m + 0.018f, turns = 3.0f;
                for (int k = 0; k < 2; ++k) {
                    std::vector<V3> path;
                    const int n = 120;
                    for (int i = 0; i <= n; ++i) {
                        const float f = float(i) / float(n), y = lerpf(from, g.bind_m - 0.012f, f);
                        const float a = (k ? -1.0f : 1.0f) * f * turns * 2.0f * kPi;
                        path.push_back(from_axis(leg_axis(side, y), v3(std::sin(a), 0, std::cos(a)), 0.11f, 0.0022f + 0.0015f * float(k)));
                    }
                    cord(path, 0.0034f, g.cord);
                }
                for (int e = 0; e < 2; ++e) {
                    std::vector<V3> ring;
                    for (int i = 0; i <= 40; ++i) {
                        const float a = 2.0f * kPi * float(i) / 40.0f;
                        ring.push_back(from_axis(leg_axis(side, e ? g.bind_m : from - 0.004f), v3(std::sin(a), 0, std::cos(a)), 0.11f, 0.003f));
                    }
                    cord(ring, 0.0036f, g.cord);
                }
                const V3 knot = from_axis(leg_axis(side, g.bind_m), v3(side * 0.6f, 0, 0.8f), 0.11f, 0.004f);
                const Skin sk = skin_at(knot);
                for (int k = 0; k < 2; ++k)
                    cord({knot, onto(knot + v3(0.008f * (k ? 1.0f : -1.0f), -0.018f, 0), 0.006f), onto(knot + v3(0.013f * (k ? 1.0f : -1.0f), -0.048f - 0.012f * float(k), 0), 0.005f)}, 0.0032f, g.cord, &sk);
            }
        }
        // The drawstring's bow.
        const V3 k0 = from_axis(v3(0, mine(1.070f), 0.0f), v3(0, 0, 1), 0.2f, 0.002f);
        const Skin sk = skin_at(k0);
        for (int k = 0; k < 2; ++k) {
            const float s = k ? 1.0f : -1.0f;
            cord({k0, onto(k0 + v3(s * 0.010f, -0.020f, 0), 0.004f), onto(k0 + v3(s * 0.014f, -0.060f - 0.01f * float(k), 0), 0.004f)}, 0.0024f, g.cord, &sk);
            cord({k0, onto(k0 + v3(s * 0.018f, 0.006f, 0), 0.006f), onto(k0 + v3(s * 0.028f, -0.008f, 0), 0.005f), k0}, 0.0024f, g.cord, &sk);
        }
    }
    // A cord right round a leg at `at`, about the axis `up`.
    V3 round(V3 at, V3 up, float a, float off) const {
        const V3 u = norm(cross(up, std::fabs(up.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0))), w = cross(up, u);
        return from_axis(at, u * std::cos(a) + w * std::sin(a), 0.11f, off);
    }
    void tie(V3 at, V3 up, float r, float drop_) {
        for (int n = 0; n < 2; ++n) {
            std::vector<V3> ring;
            for (int i = 0; i <= 40; ++i) ring.push_back(round(at + up * (0.0052f * float(n)), up, 2.0f * kPi * float(i) / 40.0f, 0.6f * r));
            cord(ring, r, g.cord);
        }
        // Its ends, from the outside of it.
        V3 k0 = at;
        float out = -1e9f;
        for (int i = 0; i < 24; ++i) {
            const V3 q = round(at, up, 2.0f * kPi * float(i) / 24.0f, r);
            const float o = float(side) * q.x + 0.5f * q.z;
            if (o > out) { out = o; k0 = q; }
        }
        const Skin sk = skin_at(k0);
        const V3 n = grad(k0), t = norm(cross(up, n));
        const V3 hang = v3(0, -1, 0);
        for (int k = 0; k < 2; ++k) {
            const float s = k ? 1.0f : -1.0f;
            cord({k0, onto(k0 + t * (s * 0.006f) + hang * (0.35f * drop_), 1.2f * r), onto(k0 + t * (s * 0.010f) + hang * (drop_ * (1.0f + 0.2f * float(k))), r)}, 0.8f * r, g.cord, &sk);
            cord({k0, onto(k0 + t * (s * 0.012f) + hang * -0.003f, 2.2f * r), onto(k0 + t * (s * 0.017f) + hang * 0.006f, 1.6f * r), k0}, 0.8f * r, g.cord, &sk);
        }
    }
    void foot_trim() {
        const V3 up = v3(0, 1, 0);
        const V3 shin = v3(foot.x, 0, foot.z + 0.004f);
        if (is(GarmentCut::Wraps)) { tie(v3(shin.x, mine(g.hem_m - 0.022f), shin.z), up, 0.0024f, 0.035f); return; }
        tie(v3(shin.x, mine(0.128f), shin.z), up, 0.0030f, 0.045f);
        // Up the back, and a cord sewn round where the sole meets it.
        std::vector<V3> line;
        for (float y = 0.055f; y < g.hem_m - 0.014f; y += 0.010f) line.push_back(from_axis(v3(shin.x, mine(y), shin.z), v3(0, 0, -1), 0.12f, 0.0f));
        seam(line, 0.022f);
        std::vector<V3> welt;
        const V3 mid = v3(0.5f * (foot.x + ball.x) + 0.006f * float(side), floor_ + 0.0062f, 0.5f * (foot.z + ball.z));
        for (int i = 0; i <= 72; ++i) {
            const float a = 2.0f * kPi * float(i) / 72.0f;
            const V3 dir = v3(std::sin(a), 0, std::cos(a));
            float r0 = 0.01f, r1 = 0.19f;
            for (int b = 0; b < 16; ++b) { const float r = 0.5f * (r0 + r1); (footprint(mid + dir * r) < -0.0022f ? r0 : r1) = r; }
            welt.push_back(mid + dir * r0);
        }
        cord(welt, 0.0020f, g.cord);
    }
    void cap_trim() {
        // Four panels, sewn over the crown: brow to nape, and ear to ear.
        const V3 mid = v3(0, mine(1.700f), -0.005f);
        for (int w = 0; w < 2; ++w) {
            std::vector<V3> line;
            for (int i = 0; i <= 90; ++i) {
                const float a = kPi * float(i) / 90.0f;
                const V3 dir = w ? v3(std::cos(a), std::sin(a), 0) : v3(0, std::sin(a), std::cos(a));
                const V3 q = from_axis(mid, dir, 0.18f, 0.0f);
                if (cut(q) > 0.016f && (w == 0 || cut(q) > 0.02f) && !(w && std::fabs(q.x) < 0.012f)) line.push_back(q);
                else if (line.size() > 1 && !(w && std::fabs(q.x) < 0.012f)) { break; }
            }
            seam(line, 0.020f);
        }
        // The ties, hanging from the flaps.
        const Skin head = [&] { Skin s; s[body.find("Head")] = 1.0f; return s; }();
        for (int s = -1; s <= 1; s += 2) {
            const V3 a = from_axis(v3(0, mine(kFlapFoot + 0.010f), kFlapZ), v3(float(s), 0, 0), 0.16f, 0.001f);
            cord({a, a + v3(float(s) * 0.004f, -0.014f, 0.002f), a + v3(float(s) * 0.002f, -0.045f, 0.006f), a + v3(float(s) * -0.004f, -0.085f, 0.008f)}, 0.0021f, g.cord, &head);
        }
    }

    void lacing() {
        if (g.open_m <= 0.0f) return;
        const int rows = (std::max)(2, int(g.open_m / 0.027f));
        auto eye = [&](int i, float side, float off) {
            const float y = neck_front() - 0.012f - (g.open_m - 0.016f) * float(i) / float(rows);
            return onto(v3(side * (open_half(y) + 0.011f), mine(y), 0.12f), off);
        };
        for (int i = 0; i < rows; ++i)
            for (int k = 0; k < 2; ++k) {
                const float s = k ? 1.0f : -1.0f;
                const V3 a = eye(i, s, -0.002f), b = eye(i + 1, -s, -0.002f);
                const V3 mid = mix(eye(i, s, 0.002f), eye(i + 1, -s, 0.002f), 0.5f) + v3(0, 0, 0.001f + 0.002f * float(k));
                cord({a, eye(i, s, 0.0025f), mid, eye(i + 1, -s, 0.0025f), b}, 0.0019f, g.cord);
            }
        // Its ends, hanging from the top pair of holes.
        for (int k = 0; k < 2; ++k) {
            const float s = k ? 1.0f : -1.0f;
            const V3 a = eye(0, s, 0.002f);
            std::vector<V3> path = {eye(0, s, -0.002f), a};
            for (int i = 1; i <= 6; ++i) {
                const float f = float(i) / 6.0f;
                path.push_back(onto(a + v3(s * (0.014f * f + 0.004f * std::sin(5.0f * f)), -(0.05f + 0.015f * float(k)) * f, 0.01f), 0.0035f));
            }
            const Skin fixed = skin_at(a);
            cord(path, 0.0019f, g.cord, &fixed);
        }
    }

    void belt() {
        if (g.belt_y <= 0.0f) return;
        const int around = 112;
        const float hh = 0.5f * g.belt_h, t = 0.0045f;
        // Up, out, normal up, normal out, in from the edge.
        const float prof[7][5] = {{-1.0f, -0.6f, -1.0f, 0.0f, 0.0f}, {-1.0f, 0.5f, -0.8f, 0.6f, 0.0f}, {-0.82f, 1.0f, -0.2f, 1.0f, 0.004f},
                                  {0.0f, 1.12f, 0.0f, 1.0f, 0.02f},  {0.82f, 1.0f, 0.2f, 1.0f, 0.004f}, {1.0f, 0.5f, 0.8f, 0.6f, 0.0f},
                                  {1.0f, -0.6f, 1.0f, 0.0f, 0.0f}};
        auto out_at = [&](float a, float y) {
            const V3 dir = v3(std::sin(a), 0, std::cos(a));
            float r0 = 0.02f, r1 = 0.26f;
            for (int b = 0; b < 16; ++b) { const float r = 0.5f * (r0 + r1); (field(v3(0, y, -0.008f) + dir * r) < 0.0f ? r0 : r1) = r; }
            return r0;
        };
        std::vector<uint32_t> last, first;
        for (int i = 0; i <= around; ++i) {
            const float a = 2.0f * kPi * float(i % around) / float(around);
            const V3 dir = v3(std::sin(a), 0, std::cos(a));
            // It sits a little lower in front.
            const float yc = mine(g.belt_y) - 0.006f * std::cos(a);
            float r = 0.0f;
            for (int k = -1; k <= 1; ++k) r = (std::max)(r, out_at(a, yc + hh * float(k)));
            const V3 q = v3(0, yc, -0.008f) + dir * r;
            const V3 gr = grad(q, 0.012f);
            const V3 n = norm(v3(gr.x, 0, gr.z));
            const Skin s = skin_at(q);
            std::vector<uint32_t> ring;
            if (i == around) ring = first;
            else for (int k = 0; k < 7; ++k)
                ring.push_back(add(q + v3(0, prof[k][0] * hh, 0) + n * (prof[k][1] * t), norm(v3(0, prof[k][2], 0) + n * prof[k][3]), g.belt,
                                   prof[k][4], (k == 0 || k == 6) ? 0.3f : 1.0f, s));
            if (i == 0) first = ring;
            for (int k = 0; !last.empty() && k < 6; ++k) {
                tri(last[size_t(k)], ring[size_t(k)], ring[size_t(k + 1)]);
                tri(last[size_t(k)], ring[size_t(k + 1)], last[size_t(k + 1)]);
            }
            last = ring;
        }
        // Knotted in front: a turn over the belt, and its two ends.
        const float a0 = 0.16f;
        const V3 dir = v3(std::sin(a0), 0, std::cos(a0));
        const V3 k0 = v3(0, mine(g.belt_y) - 0.006f, -0.008f) + dir * (out_at(a0, mine(g.belt_y)) + t);
        const V3 across = norm(cross(v3(0, 1, 0), dir));
        const Skin s = skin_at(k0);
        strap({k0 + v3(0, hh + 0.003f, 0) - dir * 0.002f, k0 + v3(0, hh * 0.7f, 0) + dir * 0.007f, k0 + dir * 0.010f,
               k0 - v3(0, hh * 0.7f, 0) + dir * 0.007f, k0 - v3(0, hh + 0.003f, 0) - dir * 0.002f}, across, 0.013f, 0.0035f, s);
        for (int k = 0; k < 2; ++k) {
            const float sd = k ? 1.0f : -1.0f, L = k ? 0.17f : 0.13f;
            std::vector<V3> path;
            for (int i = 0; i <= 8; ++i) {
                const float f = float(i) / 8.0f;
                V3 p = k0 + across * (sd * (0.004f + 0.022f * f)) - v3(0, hh * 0.6f + L * f, 0) + dir * 0.012f;
                if (i > 0) p = onto(p, 0.007f - 0.002f * float(k));
                path.push_back(p);
            }
            // The ends hang with the cloth under them.
            strap(path, across, 0.0115f, 0.003f, s, true);
        }
    }
    // A flat strap: w across either way, d thick.
    void strap(const std::vector<V3>& path, V3 across, float w, float d, const Skin& fixed, bool hangs = false) {
        std::vector<uint32_t> last;
        for (size_t i = 0; i < path.size(); ++i) {
            const V3 t = norm(path[(std::min)(i + 1, path.size() - 1)] - path[i ? i - 1 : 0]);
            const V3 x = norm(across - t * dot(across, t));
            V3 n = cross(x, t);
            if (n.z < 0.0f) n = n * -1.0f;
            const Skin s = hangs ? skin_at(path[i]) : fixed;
            const float ww = i + 1 == path.size() ? 0.7f * w : w;
            const float pr[5][4] = {{-1.0f, -0.5f, -1.0f, -0.3f}, {-0.86f, 0.4f, -0.5f, 0.8f}, {0.0f, 0.5f, 0.0f, 1.0f}, {0.86f, 0.4f, 0.5f, 0.8f}, {1.0f, -0.5f, 1.0f, -0.3f}};
            std::vector<uint32_t> ring;
            for (int k = 0; k < 5; ++k)
                ring.push_back(add(path[i] + x * (pr[k][0] * ww) + n * (pr[k][1] * d), norm(x * pr[k][2] + n * pr[k][3]), g.belt,
                                   k == 2 ? 0.012f : 0.0f, 0.95f, s));
            for (int k = 0; !last.empty() && k < 4; ++k) {
                tri(last[size_t(k)], ring[size_t(k)], ring[size_t(k + 1)]);
                tri(last[size_t(k)], ring[size_t(k + 1)], last[size_t(k + 1)]);
            }
            last = ring;
        }
    }
};

}  // namespace

// A pair, cut a side at a time into the one mesh.
static bool build_pair(const GarmentShape& g, const CharacterModel& body, int scan_row, Garment& out, std::string& error) {
    const auto t0 = std::chrono::steady_clock::now();
    out = Garment();
    out.mesh.joints = body.joints;
    out.mesh.height = body.height;
    std::memcpy(out.mesh.root, body.root, sizeof out.mesh.root);
    std::vector<uint8_t> sculpted;
    hair::sculpted_hair(body, sculpted);
    std::vector<float> still(body.joints.size() * 12, 0.0f);
    for (size_t j = 0; j < body.joints.size(); ++j) still[j * 12] = still[j * 12 + 5] = still[j * 12 + 10] = 1.0f;
    std::shared_ptr<Maker> two[2];
    size_t cloth_tris = 0;
    int loops = 0, stitches = 0;
    for (int n = 0; n < 2; ++n) {
        two[n] = std::make_shared<Maker>(Maker{g, body, out.mesh, scan_row});
        Maker& k = *two[n];
        k.side = n ? -1 : 1;
        for (int i = 0; i + 1 < kMarkN; ++i) {
            const int j = body.find(kMarks[i]);
            if (j < 0) { error = std::string("a body with no ") + kMarks[i]; return false; }
            k.mark[i] = body.joints[size_t(j)].rest_p[1];
        }
        k.mark[kMarkN - 1] = body.height;
        bool all = true;
        auto joint = [&](const char* name) {
            const int j = body.find((std::string(name) + (n ? "_r" : "_l")).c_str());
            all = all && j >= 0;
            return j < 0 ? v3(0, 0, 0) : vec(body.joints[size_t(j)].rest_p);
        };
        k.pelvis = body.find(n ? "foot_r" : "foot_l");   // for what is near no skin
        k.foot = joint("foot");
        k.ball = joint("ball");
        if (!all || k.pelvis < 0) { error = "a body with no feet"; return false; }
        std::vector<uint8_t> mine(body.vertices.size(), 0);
        k.floor_ = 1.0f;
        for (size_t t = 0; t < body.indices.size() / 3; ++t)
            for (int i = 0; i < 3; ++i) {
                const uint32_t v = body.indices[t * 3 + size_t(i)];
                const V3 p = vec(body.vertices[v].pos);
                if (sculpted[t] || mine[v] || p.x * float(k.side) < 0.0f) continue;
                if (p.y > k.mine(g.hem_m + 0.12f)) continue;
                mine[v] = 1;
                k.verts.push_back(v);
                k.floor_ = (std::min)(k.floor_, p.y);
            }
        k.kCell = 0.0062f;
        k.kNear = 0.014f;
        k.kStep = 0.0032f;
        const V3 at = v3(k.foot.x, 0.5f * k.mine(g.hem_m), 0.5f * (k.foot.z + k.ball.z));
        const float c[3] = {at.x, at.y, at.z};
        const float half = (std::max)(0.5f * k.mine(g.hem_m) + 0.05f, 0.185f);
        hair::posed_field(body, still.data(), c, half, 0.0045f, k.skin);
        for (int i = 0; i < 3; ++i) k.skin.lo[i] += c[i];
        k.blur(g.smooth_m);
        k.index();
        const size_t was = out.mesh.indices.size();
        k.cloth();
        if (out.mesh.indices.size() == was) { error = "no cloth left after the cut"; return false; }
        cloth_tris += (out.mesh.indices.size() - was) / 3;
        k.foot_trim();
        loops += k.loops;
        stitches += k.stitches;
    }
    const std::shared_ptr<Maker> L = two[0], R = two[1];
    // Under boots, whatever is in the shaft; else what lies close.
    const float close = g.cut == GarmentCut::Boots ? 0.05f : 0.016f;
    out.covers = [L, R, close](const float q[3], float in) {
        const V3 p = vec(q);
        const Maker& k = p.x > 0.0f ? *L : *R;
        return k.cut(p) > in && k.field(p) < close;
    };
    if (g.cut == GarmentCut::Boots)
        out.tuck = [L, R](float q[3]) {
            V3 p = vec(q);
            const Maker& k = p.x > 0.0f ? *L : *R;
            const float c = k.cut(p);
            if (c < -0.075f || c > 0.10f) return;           // lower, it is not drawn
            const float over = k.field(p) + 0.007f;
            if (over <= 0.0f) return;
            p = p - k.grad(p) * (over * smooth(-0.075f, 0.0f, c));
            q[0] = p.x; q[1] = p.y; q[2] = p.z;
        };
    out.sole = g.cut == GarmentCut::Boots ? g.sole_m : 0.0f;
    out.hide.assign(body.indices.size() / 3, 0);
    size_t hid = 0;
    for (size_t t = 0; t < out.hide.size(); ++t) {
        bool in = !sculpted[t];
        for (int i = 0; i < 3 && in; ++i) {
            const float* p = body.vertices[body.indices[t * 3 + size_t(i)]].pos;
            in = (p[0] > 0.0f ? *L : *R).field(vec(p)) < -0.001f && out.covers(p, 0.030f);
        }
        out.hide[t] = in;
        hid += in;
    }
    char buf[240];
    std::snprintf(buf, sizeof buf, "%zu triangles (%zu of cloth), %d edges, %d stitches, %zu of the body's %zu hidden, %.0f ms",
                  out.mesh.indices.size() / 3, cloth_tris, loops, stitches, hid, out.hide.size(),
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    out.note = buf;
    return true;
}

bool build_garment(const GarmentShape& g, const CharacterModel& body, int scan_row, Garment& out, std::string& error) {
    if (g.cut == GarmentCut::Boots || g.cut == GarmentCut::Wraps)
        return build_pair(g, body, scan_row, out, error);
    const auto t0 = std::chrono::steady_clock::now();
    out = Garment();
    out.mesh.joints = body.joints;
    out.mesh.height = body.height;
    std::memcpy(out.mesh.root, body.root, sizeof out.mesh.root);
    // Kept by `covers`, which asks only its field and cut.
    const std::shared_ptr<Maker> made = std::make_shared<Maker>(Maker{g, body, out.mesh, scan_row});
    Maker& k = *made;
    k.pelvis = body.find("pelvis");
    k.thigh[0] = body.find("thigh_l");
    k.thigh[1] = body.find("thigh_r");
    if (k.pelvis < 0 || k.thigh[0] < 0 || k.thigh[1] < 0) { error = "a body with no hips to hang it on"; return false; }
    for (int i = 0; i + 1 < kMarkN; ++i) {
        const int j = body.find(kMarks[i]);
        if (j < 0) { error = std::string("a body with no ") + kMarks[i]; return false; }
        k.mark[i] = body.joints[size_t(j)].rest_p[1];
    }
    std::vector<uint8_t> sculpted;
    hair::sculpted_hair(body, sculpted);
    std::vector<uint8_t> is_skin(body.vertices.size(), 0);
    for (size_t t = 0; t < body.indices.size() / 3; ++t)
        for (int i = 0; i < 3; ++i) if (!sculpted[t]) is_skin[body.indices[t * 3 + size_t(i)]] = 1;
    float crown = 0.0f;
    for (uint32_t i = 0; i < is_skin.size(); ++i) if (is_skin[i]) crown = (std::max)(crown, body.vertices[i].pos[1]);
    k.mark[kMarkN - 1] = crown;
    auto onto_man = [&](const char* name, V3& out_) {
        const int j = body.find(name);
        if (j < 0) return;
        out_ = vec(body.joints[size_t(j)].rest_p);
        out_ = v3(std::fabs(out_.x), k.his(out_.y), out_.z);
    };
    onto_man("lowerarm_l", k.arm);
    onto_man("calf_l", k.knee);
    onto_man("foot_l", k.ankle);
    const bool on_head = g.cut == GarmentCut::Cap || g.cut == GarmentCut::Hood;
    for (uint32_t i = 0; i < is_skin.size(); ++i) if (is_skin[i] && (on_head || body.vertices[i].pos[1] < k.mine(1.62f))) k.verts.push_back(i);
    // The bind pose's own field, about the middle of what is covered.
    std::vector<float> still(body.joints.size() * 12, 0.0f);
    for (size_t j = 0; j < body.joints.size(); ++j) still[j * 12] = still[j * 12 + 5] = still[j * 12 + 10] = 1.0f;
    float mid = 1.15f, half = 0.50f, cell = 0.009f;
    if (g.cut == GarmentCut::Trousers) { mid = 0.58f; half = 0.56f; cell = 0.010f; k.kCell = 0.0115f; }
    if (g.cut == GarmentCut::Cap) { mid = 1.72f; half = 0.24f; cell = 0.005f; k.kCell = 0.0075f; }
    if (g.cut == GarmentCut::Hood) { mid = 1.63f; half = 0.33f; cell = 0.007f; k.kCell = 0.0090f; }
    const float at[3] = {0.0f, k.mine(mid), 0.0f};
    hair::posed_field(body, still.data(), at, half, cell, k.skin);
    for (int i = 0; i < 3; ++i) k.skin.lo[i] += at[i];
    k.blur(g.smooth_m);
    k.index();

    k.cloth();
    if (out.mesh.indices.empty()) { error = "no cloth left after the cut"; return false; }
    const size_t cloth_tris = out.mesh.indices.size() / 3;
    if (g.cut == GarmentCut::Tunic) {
        if (!g.wool) k.side_seams();
        k.lacing();
        k.belt();
    } else if (g.cut == GarmentCut::Trousers) {
        k.legs_trim();
    } else if (g.cut == GarmentCut::Cap) {
        k.cap_trim();
    }

    // What is under it, but for a margin in from every edge; and under a skirt the
    // legs stay, which a stride shows.
    out.covers = [made](const float q[3], float in) {
        const V3 p = vec(q);
        if (made->is(GarmentCut::Tunic) && made->his(p.y) < 0.87f) return false;
        return made->cut(p) > in && made->field(p) < 0.016f;
    };
    out.hide.assign(body.indices.size() / 3, 0);
    size_t hid = 0;
    for (size_t t = 0; t < out.hide.size(); ++t) {
        bool in = true;
        for (int i = 0; i < 3 && in; ++i) {
            const CharacterVertex& v = body.vertices[body.indices[t * 3 + size_t(i)]];
            // Hair that is a mesh goes under a hat whole; skin must be inside the cloth.
            in = sculpted[t] ? on_head && (g.cut == GarmentCut::Hood || k.cut(vec(v.pos)) > 0.0f)
                             : out.covers(v.pos, 0.032f) && k.field(vec(v.pos)) < -0.002f;
        }
        out.hide[t] = in;
        hid += in;
    }
    if (g.cut == GarmentCut::Cap) {
        const float n = 1.0f / std::sqrt(1.0f + 0.09f);
        out.hat.plane[1] = n;
        out.hat.plane[2] = -0.30f * n;
        out.hat.plane[3] = (k.mine(g.hem_m) - 0.30f * 0.085f + 0.002f) * n;
        out.hat.gap[0] = Maker::kFlapZ; out.hat.gap[1] = Maker::kFlapHalf - 0.004f;
        out.hat.gap[2] = k.mine(Maker::kFlapFoot) + 0.004f; out.hat.gap[3] = -1.0f;
    } else if (g.cut == GarmentCut::Hood) {
        out.hat.gap[0] = k.mine(Maker::kGapY); out.hat.gap[1] = 0.045f;
        out.hat.gap[2] = Maker::kGapX - 0.003f; out.hat.gap[3] = Maker::kGapH - 0.004f;
    }
    if (const char* path = std::getenv("BIOMES_GARMENT_OBJ"))   // to look at it in anything else
        if (FILE* f = std::fopen(path, "w")) {
            for (const CharacterVertex& v : out.mesh.vertices) std::fprintf(f, "v %f %f %f\nvn %f %f %f\n", v.pos[0], v.pos[1], v.pos[2], v.nrm[0], v.nrm[1], v.nrm[2]);
            for (size_t t = 0; t < cloth_tris * 3; t += 3) std::fprintf(f, "f %u %u %u\n", out.mesh.indices[t] + 1, out.mesh.indices[t + 1] + 1, out.mesh.indices[t + 2] + 1);
            std::fclose(f);
        }
    char buf[240];
    std::snprintf(buf, sizeof buf, "%zu triangles (%zu of cloth), %d edges, %d stitches, %zu of the body's %zu hidden, %.0f ms",
                  out.mesh.indices.size() / 3, cloth_tris, k.loops, k.stitches, hid, out.hide.size(),
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    out.note = buf;
    return true;
}

}  // namespace engine

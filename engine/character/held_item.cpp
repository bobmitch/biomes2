#include "engine/character/held_item.h"

// proc_body.h before anything that pulls in <windows.h>, whose min / max
// macros break its std::min.
#include "engine/character/proc_body.h"
#include "engine/character/character_renderer.h"

namespace engine {

using namespace proc;
using player::HeldShape;
using player::HeldPart;

uint32_t held_material_class(int material) {
    switch (material) {
        case player::kMatWood: return 6;
        case player::kMatStone: return 7;
        case player::kMatCopper: return 8;
        case player::kMatHorn: return 12;   // worked horn: smooth, not a goat's ridged class 2
        case player::kMatLeather: return 9;
        case player::kMatEmbers: return 10;
        case player::kMatMetal: return 11;
        default: return 6;
    }
}

namespace {

// One ring of a part: its middle, the way the part runs there (d), the axis
// ru is measured along (a, square to d), and the two half sizes.
struct Section {
    V3 c, d, a;
    float ra = 0.0f, rb = 0.0f;
};

// A part lofted through its sections, every vertex on kHeldBone. `u_scale`
// turns distance along the part into the shader's uv.x (a horn's ridges, a
// binding's turns); `lump` pushes the surface about by value noise (a knob's
// grain, a torch's bundle).
void loft(Builder& b, const std::vector<Section>& ss, int sides, const HeldPart& part, float u_scale, float lump,
          bool cap0 = true, bool cap1 = true, int hb = int(CharacterRenderer::kHeldBone)) {
    std::vector<Builder::Ring> rings;
    std::vector<float> along;
    float s = 0.0f;
    for (size_t i = 0; i < ss.size(); ++i) {
        if (i > 0) {
            const V3 dd = ss[i].c - ss[i - 1].c;
            s += std::sqrt(dot(dd, dd));
        }
        along.push_back(s);
        Builder::Ring r;
        r.c = ss[i].c;
        r.u = norm(ss[i].a - ss[i].d * dot(ss[i].a, ss[i].d));
        r.v = cross(norm(ss[i].d), r.u);   // u x v = d
        r.ru = ss[i].ra;
        r.rv = ss[i].rb;
        r.j0 = r.j1 = hb;
        r.w1 = 0.0f;
        rings.push_back(r);
    }
    const uint32_t cls = held_material_class(part.material);
    b.tube(rings, sides, [&](int i, float, float, V3 p) {
        Builder::Look lk;
        lk.cls = cls;
        std::memcpy(lk.rgb, part.colour, sizeof lk.rgb);
        lk.u = along[size_t(i)] * u_scale;
        if (lump > 0.0f) lk.push = 1.0f + lump * (vnoise(p * 55.0f) - 0.5f);
        return lk;
    }, cap0, cap1);
}

float haft_radius(const HeldShape& h, float y) {
    if (y <= 0.0f) return h.radius_m * lerpf(1.0f, 0.92f, clamp01(-y / (h.butt_m > 0.0f ? h.butt_m : 1.0f)));
    return h.radius_m * lerpf(1.0f, h.taper, clamp01(y / h.length_m));
}

const V3 kX = {1, 0, 0}, kY = {0, 1, 0}, kZ = {0, 0, 1};

void haft(Builder& b, const HeldShape& h) {
    std::vector<Section> ss;
    const float y0 = -h.butt_m, y1 = h.length_m;
    const int n = 2 + int((y1 - y0) / 0.08f);
    for (int i = 0; i <= n; ++i) {
        // A rounded end each way: the first and last rings drawn in.
        float y = lerpf(y0, y1, float(i) / float(n));
        float k = 1.0f;
        if (i == 0) { y = y0; k = 0.75f; }
        if (i == n) { y = y1; k = 0.75f; }
        Section s;
        s.c = v3(0, y, 0);
        s.d = kY;
        s.a = kZ;
        s.ra = s.rb = haft_radius(h, y) * k;
        ss.push_back(s);
        if (i == 0 || i == n - 1) {   // and a ring just inside each end, so the rounding is short
            Section t = s;
            t.c = v3(0, i == 0 ? y0 + 0.006f : y1 - 0.006f, 0);
            t.ra = t.rb = haft_radius(h, t.c.y);
            ss.push_back(t);
        }
    }
    loft(b, ss, 10, h.haft, 0.0f, 0.0f);
}

// An axe's head: a blade out along +Z from the handle, thick at the eye and
// thin at a flared edge, and a poll back along -Z if back_m says so.
void axe(Builder& b, const HeldShape& h) {
    const float r = haft_radius(h, h.at_m);
    const float L = h.head_length_m, W = h.width_m, T = h.thick_m;
    const float back = h.back_m > 0.0f ? h.back_m : 0.25f * r;
    struct K { float z, tx, hy, dy; };
    const K ks[] = {
        {-r - back, T * 0.42f, W * 0.20f, 0.0f},
        {-r - back * 0.5f, T * 0.5f, W * 0.22f, 0.0f},
        {0.0f, (std::max)(T * 0.5f, r * 1.25f), W * 0.24f, 0.0f},
        {r + L * 0.35f, T * 0.42f, W * 0.28f, -W * 0.02f},
        {r + L * 0.8f, T * 0.16f, W * 0.42f, -W * 0.06f},
        {r + L, T * 0.05f, W * 0.5f, -W * 0.08f},   // the edge, flared and dropped a little (a beard)
    };
    std::vector<Section> ss;
    for (const K& k : ks) {
        Section s;
        s.c = v3(0, h.at_m + k.dy, k.z);
        s.d = kZ;
        s.a = kX;
        s.ra = k.tx;
        s.rb = k.hy;
        ss.push_back(s);
    }
    loft(b, ss, 12, h.head_part, 0.0f, 0.0f);
}

// A pick's head: a point out along +Z from the handle bending down by
// curve_m at its tip, and a second along -Z of length back_m.
void pick_spike(Builder& b, const HeldShape& h, float len, float sign) {
    const float r = haft_radius(h, h.at_m);
    const int n = 8;
    std::vector<Section> ss;
    V3 prev = v3(0, h.at_m, -sign * r * 0.6f);
    for (int i = 0; i <= n; ++i) {
        const float t = float(i) / float(n);
        const V3 c = v3(0, h.at_m - h.curve_m * t * t * (len / (h.head_length_m > 0 ? h.head_length_m : 1.0f)),
                        sign * (-r * 0.6f + (len + r * 0.6f) * t));
        V3 d = i == 0 ? v3(0, 0, sign) : norm(c - prev);
        prev = c;
        Section s;
        s.c = c;
        s.d = d;
        s.a = kX;
        const float w = h.width_m * 0.5f * lerpf(1.0f, 0.06f, t * t * (0.4f + 0.6f * t));
        s.ra = w * (h.thick_m / (h.width_m > 0.0f ? h.width_m : 1.0f)) * 1.0f;
        s.rb = w;
        if (i == 0) s.ra = s.rb = (std::max)(w, r * 1.3f);
        ss.push_back(s);
    }
    // A horn's ridges: one every 3 cm along it (finer read as stripes).
    loft(b, ss, 10, h.head_part, 1.0f / 0.03f, 0.0f);
}

// A club's head: the handle swelling into a lumpy knob round at_m.
void knob(Builder& b, const HeldShape& h) {
    const float L = h.head_length_m, W = h.width_m;
    const float y0 = h.at_m - L * 0.5f;
    const int n = 10;
    std::vector<Section> ss;
    for (int i = 0; i <= n; ++i) {
        const float t = float(i) / float(n);
        const float sw = std::sin(kPi * (0.15f + 0.75f * t));   // swells, then rounds over at the top
        Section s;
        s.c = v3(0, y0 + L * t, 0);
        s.d = kY;
        s.a = kZ;
        s.ra = s.rb = lerpf(haft_radius(h, y0), W * 0.5f, smooth(0.0f, 0.55f, t)) * (i == n ? 0.55f : (0.6f + 0.4f * sw));
        ss.push_back(s);
    }
    loft(b, ss, 14, h.head_part, 0.0f, 0.22f);
}

// A spear's point (or a knife's blade): flat, its width along Z and its
// thickness along X, from at_m on up by length_m. A blade keeps a straight
// back on the -Z side and its edge on +Z.
void flat_point(Builder& b, const HeldShape& h, bool blade) {
    const float L = h.head_length_m, W = h.width_m, T = h.thick_m;
    const float r = haft_radius(h, h.at_m);
    const int n = 10;
    std::vector<Section> ss;
    for (int i = 0; i <= n; ++i) {
        const float t = float(i) / float(n);
        // Leaf-shaped: widest a third of the way up, to a point.
        float hw = blade ? W * 0.5f * (1.0f - std::pow(t, 2.2f)) * lerpf(0.75f, 1.0f, smooth(0.0f, 0.15f, t))
                         : W * 0.5f * std::sin(kPi * std::pow(t, 0.62f)) * (1.0f - 0.15f * t);
        hw = (std::max)(hw, 0.0015f);
        if (!blade && t < 0.1f) hw = (std::max)(hw, r * 1.15f);   // the socket over the handle
        Section s;
        const float zc = blade ? (-r * 0.8f + hw) : 0.0f;
        s.c = v3(0, h.at_m + L * t, zc);
        s.d = kY;
        s.a = kZ;
        s.ra = hw;
        s.rb = (std::max)(T * 0.5f * (1.0f - 0.8f * t), 0.0008f);
        if (!blade && t < 0.1f) s.rb = (std::max)(s.rb, r * 1.15f);
        ss.push_back(s);
    }
    loft(b, ss, 10, h.head_part, 1.0f / 0.05f, 0.0f);
}

// A hammer's head: a block across the handle along Z, square in section.
void hammer(Builder& b, const HeldShape& h) {
    const float L = h.head_length_m, W = h.width_m;
    const float hs = W * 0.5f * 1.41421356f;   // a square, the ring's corners on its diagonals
    const V3 a = norm(kX + kY);
    std::vector<Section> ss;
    const float zs[] = {-L * 0.5f, -L * 0.5f + 0.006f, L * 0.5f - 0.006f, L * 0.5f};
    const float ks[] = {0.85f, 1.0f, 1.0f, 0.85f};
    for (int i = 0; i < 4; ++i) {
        Section s;
        s.c = v3(0, h.at_m, zs[i]);
        s.d = kZ;
        s.a = a;
        s.ra = s.rb = hs * ks[i];
        ss.push_back(s);
    }
    loft(b, ss, 4, h.head_part, 0.0f, 0.0f);
}

// A torch's head: a bundle wrapped round the top of the handle, lumpy, its
// top glowing.
void torch(Builder& b, const HeldShape& h) {
    const float L = h.head_length_m, W = h.width_m;
    const float y0 = h.at_m - L * 0.5f;
    const int n = 8;
    std::vector<Section> ss;
    for (int i = 0; i <= n; ++i) {
        const float t = float(i) / float(n);
        Section s;
        s.c = v3(0, y0 + L * t, 0);
        s.d = kY;
        s.a = kZ;
        const float sw = lerpf(haft_radius(h, y0) * 1.2f, W * 0.5f, smooth(0.0f, 0.35f, t)) *
                         (i == n ? 0.6f : 1.0f - 0.18f * smooth(0.6f, 1.0f, t));
        s.ra = s.rb = sw;
        ss.push_back(s);
    }
    loft(b, ss, 12, h.head_part, 0.0f, 0.25f);
}

void wrap(Builder& b, const HeldShape& h, const HeldShape::Wrap& w) {
    std::vector<Section> ss;
    const int n = 4;
    for (int i = 0; i <= n; ++i) {
        const float t = float(i) / float(n);
        const float y = w.at_m - w.length_m * 0.5f + w.length_m * t;
        Section s;
        s.c = v3(0, y, 0);
        s.d = kY;
        s.a = kZ;
        const float bulge = (i == 0 || i == n) ? 1.08f : 1.25f;
        s.ra = s.rb = haft_radius(h, y) * bulge + 0.0015f;
        ss.push_back(s);
    }
    // A turn of the binding every 7 mm.
    loft(b, ss, 10, w.part, 1.0f / 0.007f, 0.0f);
}

}  // namespace

void build_held(const HeldShape& h, CharacterModel& m) {
    m = CharacterModel();
    // One joint, for the renderer's bookkeeping; the vertices name kHeldBone.
    CharacterJoint j;
    j.name = "held";
    const float ib[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::memcpy(j.inv_bind, ib, sizeof ib);
    m.joints.push_back(j);
    Builder b(m);
    haft(b, h);
    switch (h.head) {
        case player::kHeadAxe: axe(b, h); break;
        case player::kHeadPick:
            pick_spike(b, h, h.head_length_m, 1.0f);
            if (h.back_m > 0.0f) pick_spike(b, h, h.back_m, -1.0f);
            break;
        case player::kHeadKnob: knob(b, h); break;
        case player::kHeadPoint: flat_point(b, h, false); break;
        case player::kHeadBlade: flat_point(b, h, true); break;
        case player::kHeadHammer: hammer(b, h); break;
        case player::kHeadTorch: torch(b, h); break;
        default: break;
    }
    for (const HeldShape::Wrap& w : h.wraps) wrap(b, h, w);
    m.height = h.length_m;
}

void build_shield(const player::ShieldShape& s, CharacterModel& m) {
    m = CharacterModel();
    CharacterJoint j;
    j.name = "shield";
    const float ib[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::memcpy(j.inv_bind, ib, sizeof ib);
    m.joints.push_back(j);
    Builder b(m);
    const int bone = int(CharacterRenderer::kOffBone);
    const float R = s.radius_m, T = s.thick_m;
    auto part = [](const float c[3], int mat, float k) {
        HeldPart p;
        p.material = mat;
        for (int i = 0; i < 3; ++i) p.colour[i] = clamp01(c[i] * k);
        return p;
    };
    auto section = [](V3 c, V3 d, V3 a, float ra, float rb) {
        Section x;
        x.c = c; x.d = d; x.a = a; x.ra = ra; x.rb = rb;
        return x;
    };
    // The planks, upright, each its own tone; their edges round over into a groove.
    const int planks = 5;
    const float w = 2.0f * R / float(planks);
    for (int i = 0; i < planks; ++i) {
        const float x = -R + w * (float(i) + 0.5f), far_x = (std::max)(std::fabs(x) - 0.5f * w, 0.0f);
        const float tone = 0.86f + 0.28f * vnoise(v3(float(i) * 3.7f, 1.3f, 0.4f));
        std::vector<Section> ss;
        const int n = 14;
        const float tall = std::sqrt((std::max)(R * R - far_x * far_x, 0.0f)) * 0.985f;
        for (int k = 0; k <= n; ++k) {
            // Cut to the round: narrowed on its outer side as the circle comes in.
            const float y = tall * (2.0f * float(k) / float(n) - 1.0f);
            const float edge = std::sqrt((std::max)(R * R * 0.97f - y * y, 1e-6f));
            const float x0 = (std::max)(x - 0.52f * w, -edge), x1 = (std::min)(x + 0.52f * w, edge);
            const float hw = (std::max)(0.5f * (x1 - x0), 0.002f);
            // A shallow dish: the middle stands out by a seventh of the radius.
            const float cx = 0.5f * (x0 + x1), q = (cx * cx + y * y) / (R * R);
            ss.push_back(section(v3(cx, y, 0.14f * R * (1.0f - q)), kY, kX, hw, T * 0.5f));
        }
        loft(b, ss, 12, part(s.wood, player::kMatWood, tone), 0.0f, 0.0f, true, true, bone);
    }
    // A skin behind them, so no light comes between two planks or in at the rim.
    {
        std::vector<Section> ss;
        for (const float r : {1.0f, 0.85f, 0.65f, 0.4f, 0.15f, 0.02f})
            ss.push_back(section(v3(0, 0, 0.14f * R * (1.0f - r * r) - T * 0.2f), kZ, kX, R * r, R * r));
        loft(b, ss, 32, part(s.wood, player::kMatWood, 0.55f), 0.0f, 0.0f, false, false, bone);
    }
    // The rim, bound round with hide.
    {
        std::vector<Section> ss;
        const int n = 40;
        for (int k = 0; k <= n; ++k) {
            const float a = 6.2831853f * float(k) / float(n);
            const V3 at = v3(std::cos(a) * R, std::sin(a) * R, 0.0f), way = v3(-std::sin(a), std::cos(a), 0.0f);
            ss.push_back(section(at, way, kZ, T * 0.95f, T * 0.75f));
        }
        loft(b, ss, 8, part(s.rim, player::kMatLeather, 1.0f), 1.0f / 0.02f, 0.0f, false, false, bone);
    }
    // The boss, turned out of one block.
    {
        const float z = 0.13f * R, r = 0.26f * R;
        const float prof[][2] = {{0.0f, 1.0f}, {0.010f, 1.0f}, {0.018f, 0.86f}, {0.036f, 0.62f}, {0.046f, 0.3f}, {0.048f, 0.05f}};
        std::vector<Section> ss;
        for (const auto& p : prof) ss.push_back(section(v3(0, 0, z + p[0]), kZ, kX, r * p[1], r * p[1]));
        loft(b, ss, 20, part(s.boss, player::kMatWood, 1.0f), 0.0f, 0.0f, true, true, bone);
    }
    // Behind: two battens across the planks and the strap the arm goes through.
    for (int i = 0; i < 2; ++i) {
        const float y = (i ? 0.42f : -0.42f) * R, half = std::sqrt(R * R - y * y) * 0.88f;
        std::vector<Section> ss;
        for (int k = 0; k <= 8; ++k) {
            const float x = half * (float(k) / 4.0f - 1.0f), q = (x * x + y * y) / (R * R);
            ss.push_back(section(v3(x, y, 0.14f * R * (1.0f - q) - T * 0.7f), kX, kY, 0.018f, 0.008f));
        }
        loft(b, ss, 8, part(s.boss, player::kMatWood, 0.85f), 0.0f, 0.0f, true, true, bone);
    }
    m.height = R;
}

void build_bow(const player::BowStats& w, CharacterModel& m) {
    m = CharacterModel();
    CharacterJoint j;
    j.name = "bow";
    const float ib[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::memcpy(j.inv_bind, ib, sizeof ib);
    m.joints.push_back(j);
    Builder b(m);
    const int bone = int(CharacterRenderer::kBowBone), nock = int(CharacterRenderer::kNockBone);
    const float H = w.half_m, B = w.brace_m, kTip = 0.13f;     // the share of the draw a limb's end gives
    auto along = [&](const std::vector<Builder::Ring>& r, int sides, const float c[3], int mat, float u_scale) {
        const uint32_t cls = held_material_class(mat);
        b.tube(r, sides, [&](int i, float, float, V3) {
            Builder::Look lk;
            lk.cls = cls;
            std::memcpy(lk.rgb, c, sizeof lk.rgb);
            lk.u = float(i) * u_scale;
            return lk;
        }, true, true);
    };
    auto limb = [&](float t) { return v3(0, 0, -(B + 0.01f) * std::pow(t, 1.9f)); };
    {
        std::vector<Builder::Ring> r;
        const int n = 28;
        for (int i = 0; i <= n; ++i) {
            const float y = 2.0f * float(i) / float(n) - 1.0f, t = std::fabs(y);
            Builder::Ring q;
            q.c = limb(t);
            q.c.y = y * H;
            q.v = kX;
            q.u = kZ;                            // flat across, deep at the grip
            const float grip = 1.0f - smooth(0.0f, 0.16f, t);
            q.ru = lerpf(0.0085f, 0.0045f, t) + 0.008f * grip;
            q.rv = lerpf(0.0145f, 0.0065f, t) - 0.002f * grip;
            q.j0 = bone;
            q.j1 = nock;
            q.w1 = kTip * t * t;
            r.push_back(q);
        }
        along(r, 10, w.wood, player::kMatWood, 0.0f);
    }
    {   // the grip, bound
        std::vector<Builder::Ring> r;
        for (int i = 0; i <= 8; ++i) {
            Builder::Ring q;
            q.c = v3(0, -0.055f + 0.11f * float(i) / 8.0f, 0);
            q.u = kZ;
            q.v = kX;
            q.ru = 0.0185f;
            q.rv = 0.0148f;
            q.j0 = q.j1 = bone;
            r.push_back(q);
        }
        const float hide[3] = {0.3f, 0.19f, 0.11f};
        along(r, 12, hide, player::kMatLeather, 0.11f / 8.0f / 0.007f);
    }
    for (int s = -1; s <= 1; s += 2) {           // the string, tip to nock, straight whatever the draw
        std::vector<Builder::Ring> r;
        V3 tip = limb(0.985f);
        tip.y = float(s) * 0.985f * H;
        const V3 mid = v3(0, 0, -B);
        for (int i = 0; i <= 4; ++i) {
            const float t = float(i) / 4.0f;
            Builder::Ring q;
            q.c = tip * (1.0f - t) + mid * t;
            q.u = kZ;
            q.v = kX;
            q.ru = q.rv = 0.0024f;
            q.j0 = bone;
            q.j1 = nock;
            q.w1 = lerpf(kTip, 1.0f, t);
            r.push_back(q);
        }
        along(r, 6, w.cord, player::kMatLeather, 0.0f);
    }
    m.height = H;
}

void held_flame_point(const HeldShape& h, float out[3]) {
    out[0] = 0.0f;
    out[2] = 0.0f;
    out[1] = h.head == player::kHeadTorch ? h.at_m + h.head_length_m * 0.5f : h.length_m;
}

}  // namespace engine

#include "engine/character/held_item.h"

// proc_body.h before anything that pulls in <windows.h>, whose min / max
// macros break its std::min.
#include "engine/character/proc_body.h"
#include "engine/character/character_renderer.h"

namespace engine {

using namespace proc;

namespace {

// The shading classes character.hlsl knows (quad_surface).
const uint32_t kClsSkin = 1;   // a plain colour, finely mottled: the stone wedge for now
const uint32_t kClsWood = 6;   // grain along +Y

}  // namespace

void build_test_haft(CharacterModel& m, float radius) {
    m = CharacterModel();
    // One joint, for the renderer's bookkeeping; the vertices name kHeldBone.
    CharacterJoint j;
    j.name = "held";
    const float ib[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    std::memcpy(j.inv_bind, ib, sizeof ib);
    m.joints.push_back(j);
    const int hb = int(CharacterRenderer::kHeldBone);
    Builder b(m);
    // The haft: 0.14 m below the fist to 0.55 m above it, tapering a little.
    {
        const float wood[3] = {0.54f, 0.36f, 0.19f};
        std::vector<Builder::Ring> rings;
        const float ys[] = {-0.14f, -0.12f, 0.0f, 0.2f, 0.4f, 0.53f, 0.55f};
        const float rs[] = {0.80f, 1.0f, 1.0f, 0.95f, 0.9f, 0.88f, 0.70f};
        for (int i = 0; i < 7; ++i) {
            Builder::Ring r;
            r.c = v3(0, ys[i], 0);
            r.u = v3(0, 0, 1);    // u x v = +Y, the way the tube runs
            r.v = v3(1, 0, 0);
            r.ru = r.rv = radius * rs[i];
            r.j0 = r.j1 = hb;
            r.w1 = 0.0f;
            rings.push_back(r);
        }
        b.tube(rings, 10, [&](int i, float, float, V3) {
            Builder::Look lk;
            lk.cls = kClsWood;
            std::memcpy(lk.rgb, wood, sizeof wood);
            lk.u = ys[i];
            return lk;
        }, true, true);
    }
    // The wedge: out along +Z near the top, thin at its edge -- which way the
    // blade of whatever this becomes will face.
    {
        const float stone[3] = {0.47f, 0.47f, 0.45f};
        std::vector<Builder::Ring> rings;
        const float zs[] = {-0.01f, 0.05f, 0.12f};
        const float tx[] = {0.016f, 0.013f, 0.003f};   // half thickness across
        const float hy[] = {0.035f, 0.05f, 0.075f};    // half height along the haft
        for (int i = 0; i < 3; ++i) {
            Builder::Ring r;
            r.c = v3(0, 0.46f, zs[i]);
            r.u = v3(1, 0, 0);    // u x v = +Z
            r.v = v3(0, 1, 0);
            r.ru = tx[i];
            r.rv = hy[i];
            r.j0 = r.j1 = hb;
            rings.push_back(r);
        }
        b.tube(rings, 8, [&](int, float, float, V3) {
            Builder::Look lk;
            lk.cls = kClsSkin;
            std::memcpy(lk.rgb, stone, sizeof stone);
            return lk;
        }, true, true);
    }
    m.height = 0.55f;
}

}  // namespace engine

// --translucent-test (docs/adr-013 phase 1): the guard that the TRANSLUCENT
// pass draws at all, draws SOFTLY rather than as a cut-out, is cut by the
// depth it tests against, and applies its OWN haze at the element's own
// distance. Nothing else in the engine can see any of those.
bool  g_trans_test = false;
float g_trans_near[3] = {0, 0, 0}, g_trans_far[3] = {0, 0, 0};
float g_trans_ground[3] = {0, 0, 0}, g_trans_buried[3] = {0, 0, 0};
int   g_trans_emit_near = 0, g_trans_emit_far = 0;
int   g_trans_emit_ground = 0, g_trans_emit_buried = 0;
bool  g_trans_ground_ok = false;
// BIOMES_TRANS_BURIED_UP=1: the depth test's MUTANT. It puts the buried
// subject the same distance ABOVE the ground instead of below, where it
// must be drawn -- so the check that says "an element behind the ground is
// not drawn" can be watched going red. Without it the check is only ever
// seen passing, and a check that has never failed has never been tested;
// this one spent two sessions reporting the drift in its own box.
bool  g_trans_buried_up = std::getenv("BIOMES_TRANS_BURIED_UP") != nullptr;
// ...and how far down, and how big. Both are env vars because the right
// answer is a SWEEP: the box has to land where the frame is quiet AND
// clear of three other subjects, and neither is predictable from the
// camera -- the first three attempts at it were arithmetic on a
// projection nothing printed.
float g_trans_buried_m =
    std::getenv("BIOMES_TRANS_BURIED_M") ? float(std::atof(std::getenv("BIOMES_TRANS_BURIED_M"))) : 24.0f;
float g_trans_buried_scale =
    std::getenv("BIOMES_TRANS_BURIED_SCALE") ? float(std::atof(std::getenv("BIOMES_TRANS_BURIED_SCALE"))) : 1.0f;
float g_trans_near_d = 0.0f, g_trans_far_d = 0.0f, g_trans_far_size = 1.1f;
// Phase 2's sorting pair: one ray, two depths, overlapping on screen.
const float kTransPairNear = 5.0f, kTransPairFar = 13.0f;
// The sort's cap, mirrored for the guard (engine/particles/particle_sort.h).
const int kTransSortNCheck = 2048;
float g_trans_pair_near[3] = {0, 0, 0}, g_trans_pair_far[3] = {0, 0, 0};
// --particle-burst (ADR-008 phase 2): the guard that the particle layer
// has something to draw. Nothing else in the engine can see it.
bool  g_particle_burst = false;
// Where the lighting burst was thrown, and whether there was ground to
// throw it over: the group light's subject (ADR-008 decision 7).
float g_particle_lit[3] = {0.0f, 0.0f, 0.0f};
bool  g_particle_lit_ok = false;
int   g_particle_emitted = 0;
int   g_particle_fail = 0;
// --emitter-cycle (with --shot): put an emissive piece into whatever
// build is loaded, settle the surface cache, take it away again,
// settle, and assert the room is back where it started. A COLD START
// CANNOT SEE A FAILURE HERE -- the atlas is filled and every piece
// traced, so a save renders right while the session that did the
// removal does not, which is exactly how one was reported.
bool  g_emitter_cycle = false;
// Where to put it: the camera's own reach by default, or --emitter-at,
// which is how the ring the invalidation dirties gets tested at all --
// the interesting pieces are the ones FURTHEST from the lamp.
float g_emitter_at[3] = {0.0f, 0.0f, 0.0f};
bool  g_emitter_at_set = false;
float g_particle_at[3] = {0.0f, 0.0f, 0.0f};
// Where the landing bursts were thrown, so on_hit has a collision to hang
// its dust on, and whether that ground is in shot.
float g_particle_land[3] = {0.0f, 0.0f, 0.0f};
bool  g_particle_landed = false;
bool  g_particle_in_frame = false;
int   g_particle_sparks = 0;   // the ADDITIVE pass's own subjects
// --dig-tunnel's geometry, for --adapt-test's walk in: the entrance (x, z),
// the heading, the floor's height and the ground's at the entrance.
struct TestTunnel { bool dug = false; float x0 = 0, z0 = 0, fx = 0, fz = 1, floor_y = 0, h0 = 0; } g_tunnel;

// The caves' glowing mushrooms in a report: what is populated, drawn and
// picked, and the nearest cluster for a --cam.
void write_mushroom_report(FILE* f, float x, float y, float z) {
    engine::GlowMushrooms& gm = g_renderer.mushrooms();
    std::fprintf(f, "mushrooms: %zu caves populated, %zu clusters, %zu mushrooms, %zu drawn, %zu picked\n",
                 gm.caves_populated(), gm.clusters(), gm.mushrooms(), gm.drawn(), gm.picked());
    const float p[3] = {x, y, z};
    float c[3];
    if (gm.nearest(p, c))
        std::fprintf(f, "  nearest cluster: (%.1f, %.1f, %.1f), %.1f m away\n", c[0], c[1], c[2],
                     std::sqrt((c[0] - x) * (c[0] - x) + (c[1] - y) * (c[1] - y) + (c[2] - z) * (c[2] - z)));
}

// What the particle layer's lighting kinds are putting into the light list
// (ADR-008 decision 7), and -- the thing worth reading -- what each one is
// WORTH against the placed lights beside it. A particle light has no
// reserved budget: it joins the one importance sort, lumens over distance
// squared, so a fire near the camera outranks a shower across the clearing
// by arithmetic rather than by a rule anybody has to maintain. This line
// prints that arithmetic rather than asserting the rule.
void write_particle_light_report(FILE* f, float x, float y, float z) {
    if (!g_renderer.particles().ready()) return;
    std::vector<engine::LocalLight> pl;
    g_renderer.particles().lights(pl);
    float total = 0.0f;
    for (size_t i = 0; i < pl.size(); ++i) total += pl[i].lumens;
    std::fprintf(f, "particle lights: %zu alight, %.0f lm in all%s\n", pl.size(), total,
                 g_renderer.particle_lights() ? "" : " (SUPPRESSED, --no-particle-lights)");
    // SMOKE (docs/adr-014 phase 1), beside the lights because it comes off
    // the same ones. A still runs no emitters unless --burn asks, so a zero
    // here with fires in frame means --burn was not given -- which is worth
    // printing rather than leaving someone to wonder why a campfire in shot
    // has no plume.
    {
        int fires = 0;
        for (const engine::LocalLight& l : g_renderer.lights())
            if (l.flicker > 0.0f && l.lumens >= 100.0f) ++fires;
        std::fprintf(f, "smoke: %d live off %d flame%s%s; %d fire%s lighting the plumes "
                        "(ADR-013 decision 5)%s\n",
                     int(g_smoke_field.size()), fires, fires == 1 ? "" : "s",
                     g_smoke ? "" : " (SUPPRESSED, --no-smoke)",
                     g_renderer.translucent_emitters(),
                     g_renderer.translucent_emitters() == 1 ? "" : "s",
                     g_renderer.translucent_emitters() ? "" : " -- lit by the KEY light alone");
        std::fprintf(f, "smoke rules: %d of %d steering down the gradient, %d sealed under "
                        "a ceiling with nowhere to go%s\n",
                     g_smoke_field.blocked(), int(g_smoke_field.size()), g_smoke_field.sealed(),
                     g_smoke_escape ? "" : " (MUTANT: --no-smoke-escape, the gradient ignored)");
    }
    auto importance = [&](const engine::LocalLight& l) {
        const float dx = l.pos[0] - x, dy = l.pos[1] - y, dz = l.pos[2] - z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        return l.lumens / (d2 > 1.0f ? d2 : 1.0f);
    };
    // The best placed light, for scale.
    const engine::LocalLight* top = nullptr;
    for (const engine::LocalLight& l : g_renderer.lights())
        if (!top || importance(l) > importance(*top)) top = &l;
    for (size_t i = 0; i < pl.size(); ++i) {
        const float dx = pl[i].pos[0] - x, dy = pl[i].pos[1] - y, dz = pl[i].pos[2] - z;
        std::fprintf(f, "  %08x: %.0f lm at (%.1f, %.1f, %.1f), %.1f m off, importance %.2f",
                     pl[i].id, pl[i].lumens, pl[i].pos[0], pl[i].pos[1], pl[i].pos[2],
                     std::sqrt(dx * dx + dy * dy + dz * dz), importance(pl[i]));
        if (top)
            std::fprintf(f, " against the best placed light's %.2f (%s)", importance(*top),
                         importance(*top) > importance(pl[i]) ? "the placed one wins"
                                                              : "this one wins");
        std::fprintf(f, "\n");
    }
}

int run_shot(const engine::TestRun& args) {
    const bool debug_layer = args.debug_layer;
    const HWND hwnd = args.hwnd;
    const char* cmdline = args.cmdline;
    const std::string& hl = args.hl;
    const std::string& shot_path = args.shot_path;
    const double shot_altitude = args.shot_altitude;
    const bool sea_shot = args.sea_shot;
    const bool have_cam = args.have_cam;
    const float* cam_arg = args.cam;
    const bool headless = true;   // nobody is there to press OK
    std::string error;
    // --sea-shot has already placed the camera on a coast; do not stamp
    // the fixed vantage over it.
    if (!sea_shot) {
        // The fixed vantage, relative to the start: 70 m behind it
        // and 22 m up, looking at it.
        g_camera.x = g_spawn.x + 10.0f; g_camera.z = g_spawn.z - 70.0f;
        g_camera.y = g_world.ground().height(g_camera.x, g_camera.z) + 22.0f;
        g_camera.yaw = 0.15f; g_camera.pitch = -0.42f;
        if (shot_altitude > 0.0) {
            g_camera.y = float(shot_altitude);
            g_camera.pitch = -0.30f;
        }
    }
    if (have_cam) {
        g_camera.x = cam_arg[0]; g_camera.y = cam_arg[1]; g_camera.z = cam_arg[2];
        g_camera.yaw = cam_arg[3]; g_camera.pitch = cam_arg[4];
    }
    {
        const std::string cl = cmdline ? cmdline : "";
        // --ground: the camera's x and z, at eye height on the ground.
        if (cl.find("--ground") != std::string::npos)
            g_camera.y = g_world.ground().height(g_camera.x, g_camera.z) + 1.7f;
        const size_t ln = cl.find("--lights ");
        if (ln != std::string::npos) scatter_lights(std::atoi(cl.c_str() + ln + 9));
    }
    engine::ViewConstants v = {};
    // --still-t <s>: the still's own clock -- what a flame's flicker and
    // wander read. Two stills a tenth of a second apart are how a
    // moving shadow is measured (0 by default, as every still was).
    float still_t = 0.0f;
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t st = cl.find("--still-t ");
        if (st != std::string::npos) still_t = float(std::atof(cl.c_str() + st + 10));
    }
    fill_view(g_camera, g_res_w, g_res_h, still_t, v);

    // --plant <kind> <ahead m> <side m> [variant] [scale] (repeatable): one
    // of the undergrowth stood in front of the camera; --plant-sheet: one of
    // every kind in two rows, small ones before. How a model is judged.
    {
        const std::string cm(cmdline ? cmdline : "");
        engine::Undergrowth& U = g_renderer.undergrowth();
        std::vector<engine::Undergrowth::Inst> ex;
        float fwd[3], right[3], up[3];
        g_camera.basis(fwd, right, up);
        const float fl = (std::max)(std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]), 1e-4f);
        auto stand = [&](int kind, float ahead, float side, int variant, float scale) {
            engine::Undergrowth::Inst p = {};
            p.x = g_camera.x + fwd[0] / fl * ahead + right[0] * side;
            p.z = g_camera.z + fwd[2] / fl * ahead + right[2] * side;
            p.y = g_world.ground_below(p.x, p.z, g_camera.y + 3.0f);
            p.scale = scale;
            p.yaw = 1.7f * float(ex.size());
            p.r0 = p.r1 = 0.5f;
            p.kind = uint16_t(kind);
            p.variant = uint8_t(variant % engine::Undergrowth::kVariants);
            p.id = ~uint64_t(0) - ex.size();
            ex.push_back(p);
        };
        for (size_t at = cm.find("--plant "); at != std::string::npos; at = cm.find("--plant ", at + 8)) {
            char name[40] = {};
            float a = 3.0f, s = 0.0f, k = 1.0f;
            int v2 = 0;
            if (std::sscanf(cm.c_str() + at + 8, "%39s %f %f %d %f", name, &a, &s, &v2, &k) < 1) continue;
            for (int q = 0; q < U.kind_count(); ++q) if (U.kind(q).name == name) stand(q, a, s, v2, k);
        }
        if (cm.find("--plant-sheet") != std::string::npos) {
            int nb = 0, ns = 0, b = 0, s = 0;
            for (int q = 0; q < U.kind_count(); ++q) ++(U.kind(q).bush() ? nb : ns);
            for (int q = 0; q < U.kind_count(); ++q) {
                if (U.kind(q).bush()) stand(q, 6.4f, (float(b++) - 0.5f * float(nb - 1)) * 2.1f, 0, 1.0f);
                else stand(q, 3.3f, (float(s++) - 0.5f * float(ns - 1)) * 0.62f, 0, 1.0f);
            }
        }
        if (!ex.empty()) U.set_extras(ex);
    }

    // --splats <n> (docs/adr-018 phase 4): n splats of blood laid on the
    // edited ground in a 6 m patch 6 m ahead -- what --gpu-profile needs
    // to time the pass with a known number in view.
    {
        const std::string cm(cmdline ? cmdline : "");
        const size_t sp = cm.find("--splats ");
        if (sp != std::string::npos && g_renderer.splats().ready()) {
            const int n = (std::max)(0, (std::min)(engine::Splats::kMax, std::atoi(cm.c_str() + sp + 9)));
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            float fl = std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
            if (fl < 1e-4f) fl = 1.0f;
            const float cx = g_camera.x + fwd[0] / fl * 6.0f, cz = g_camera.z + fwd[2] / fl * 6.0f;
            const float red[3] = {0.44f, 0.05f, 0.04f};
            uint32_t h = 12345u;
            auto rnd = [&]() { h = h * 1664525u + 1013904223u; return float(h >> 8) / 16777216.0f; };
            for (int i = 0; i < n; ++i) {
                const float x = cx + (rnd() - 0.5f) * 6.0f, z = cz + (rnd() - 0.5f) * 6.0f;
                const float at[3] = {x, g_world.ground_below(x, z, g_camera.y + 5.0f), z};
                const float nn[3] = {0.0f, 1.0f, 0.0f};
                g_renderer.splats().add(at, nn, 0.4f + 0.6f * rnd(), red, 1e6f, uint32_t(i) * 7919u);
            }
            // Pressed into the grass as they land, and held for the
            // still (the window presses each once and lets it recover).
            if (g_trample && n > 0) {
                g_renderer.trample().clear_stamps();
                stamp_trample();
                g_renderer.trample().hold_current();
                g_renderer.trample().clear_stamps();
            }
        }
    }

    // --creature <kind> <ahead m> [stars] [side m] [health share]
    // [speed m/s] [pose] [turn deg] (repeatable): a creature stood on the
    // ground in front of the camera for the still, facing it -- what a
    // still of a body, or of its nameplate with --ui, needs (ADR-017). A
    // share under 1 marks it struck a moment ago, so its plate shows at
    // any distance. `speed` animates its gait in place, `pose` is 0 idle,
    // 1 grazing, 2 alert, 3 to 4 its blow (3.5 landing), 4 dead, and `turn` turns it from
    // facing the camera (90: side on). Its animator is run 3 s first.
    if (g_creatures_ok) {
        const std::string cm(cmdline ? cmdline : "");
        bool any = false;
        std::vector<std::pair<uint32_t, int> > still_actions;
        std::map<uint32_t, int> still_rear;      // a quadruped's blow: the frame it begins, to stand where asked at the last
        float fwd[3], right[3], up[3];
        g_camera.basis(fwd, right, up);
        float fl = std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
        if (fl < 1e-4f) fl = 1.0f;
        const float fx = fwd[0] / fl, fz = fwd[2] / fl;
        for (size_t cp = cm.find("--creature "); cp != std::string::npos; cp = cm.find("--creature ", cp + 11)) {
            char kid[64] = {};
            float ahead = 6.0f, stars = 0.0f, side = 0.0f, share = 1.0f, spd = 0.0f, pose = 0.0f, turn = 0.0f;
            if (std::sscanf(cm.c_str() + cp + 11, "%63s %f %f %f %f %f %f %f", kid, &ahead, &stars, &side, &share,
                            &spd, &pose, &turn) < 2)
                continue;
            const int k = g_creature_table.find(kid);
            if (k < 0) continue;
            const float x = g_camera.x + fx * ahead + right[0] * side;
            const float z = g_camera.z + fz * ahead + right[2] * side;
            const float pos[3] = {x, g_world.ground_below(x, z, g_camera.y + 50.0f), z};
            const uint32_t id = g_creatures.spawn_at(k, pos, std::atan2(-fx, -fz) + turn * 0.017453293f,
                                                     12.0 * 3600.0, int(stars));
            if (spd > 0.0f) g_anim_speed_override[id] = spd;
            if (engine::mobs::Mob* m = g_creatures.find_live(id)) {
                m->anim = int(pose) <= 2 ? int(pose) : 0;
                // 3 to 4 is how far through the blow's move it stands, 3.5 landing.
                if (int(pose) == 3) g_mob_move_u[id] = (pose - 3.0f) * 2.0f - 1.0f;
                if (int(pose) == 3 && g_creature_table.kinds[size_t(k)].quadruped()) {
                    const float u = (pose - 3.0f) * 2.0f - 1.0f;
                    const float t = g_creature_table.kinds[size_t(k)].attack.windup_s + u * (u < 0.0f ? g_creature_table.kinds[size_t(k)].attack.windup_s : 0.6f);
                    still_rear[id] = 90 - int(t * 30.0f + 0.5f);
                } else if (int(pose) >= 3) still_actions.push_back(std::make_pair(id, int(pose)));
                if (share < 1.0f) {
                    m->health = engine::mobs::mob_max_health(g_creature_table, *m) * share;
                    g_creature_hurt_at[id] = wall_s();
                }
            }
            any = true;
        }
        if (any) {
            // The nameplates measure from the player's feet: put them
            // under the camera.
            g_feet[0] = g_camera.x;
            g_feet[2] = g_camera.z;
            g_feet[1] = g_world.ground_below(g_camera.x, g_camera.z, g_camera.y + 2.0f);
            const float from[3] = {g_camera.x, g_camera.y, g_camera.z};
            // Three seconds of its life, so a gait is under way and a
            // grazer has its head down; a butt or a death is begun part
            // way through so the still catches it.
            for (int f = 0; f < 90; ++f) {
                for (const auto& sr : still_rear) {
                    const auto q = g_mob_quad.find(sr.first);
                    const engine::mobs::Mob* sm = g_creatures.find_live(sr.first);
                    if (f != sr.second || q == g_mob_quad.end() || !sm) continue;
                    const auto& A = g_creature_table.kinds[size_t(sm->kind)].attack;
                    q->second.trigger_action(A.windup_s, A.leap_s);
                }
                if (f == 72)
                    for (const auto& sa : still_actions) {
                        const auto q = g_mob_quad.find(sa.first);
                        const auto h = g_mob_anim.find(sa.first);
                        const engine::mobs::Mob* sm = g_creatures.find_live(sa.first);
                        if (sm && !g_creature_table.kinds[size_t(sm->kind)].attack.move.empty()) continue;
                        if (h != g_mob_anim.end() && sa.second == 3) h->second.trigger_action(nullptr, 0.78f);
                        if (q != g_mob_quad.end()) q->second.die();
                    }
                publish_creatures(1.0f / 30.0f, from);
            }
        }
    }

    // --guide-pose <pose> [ahead m] [t s] [turn deg] [talk 0|1] [up m]
    // (ADR-022 phase 3): the eagle in front of the camera, in a pose
    // (perch, soar, flap, glide, flare, takeoff), `t` seconds into it,
    // facing the camera turned `turn` degrees; perched on the ground,
    // flying `up` metres over it (1 by default). Repeatable.
    {
        const std::string cl = cmdline ? cmdline : "";
        int placed = 0;
        for (size_t gp = cl.find("--guide-pose "); gp != std::string::npos && g_guide_model_index >= 0;
             gp = cl.find("--guide-pose ", gp + 13)) {
            char pn[32] = {};
            float ahead = 6.0f, t = 1.5f, turn = 0.0f, talk = 0.0f, up = 1.0f;
            if (std::sscanf(cl.c_str() + gp + 13, "%31s %f %f %f %f %f", pn, &ahead, &t, &turn, &talk, &up) < 1)
                continue;
            const int pose = engine::BirdAnimator::pose_from(pn);
            if (pose < 0) { std::fprintf(stderr, "--guide-pose: no pose '%s'\n", pn); continue; }
            float fwd[3], right[3], upv[3];
            g_camera.basis(fwd, right, upv);
            float fl = std::sqrt(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
            if (fl < 1e-4f) fl = 1.0f;
            const float fx = fwd[0] / fl, fz = fwd[2] / fl;
            GuideBody gb;
            gb.anim.bind(g_guide_model.get(), g_guide_rig);
            gb.anim.set_scale(g_guide_scale);
            gb.anim.snap(pose);
            gb.pos[0] = g_camera.x + fx * ahead;
            gb.pos[2] = g_camera.z + fz * ahead;
            gb.pos[1] = g_world.ground_below(gb.pos[0], gb.pos[2], g_camera.y + 50.0f) +
                        (pose == engine::BirdAnimator::kPerch ? 0.0f : up);
            gb.yaw = std::atan2(-fx, -fz) + turn * 0.017453293f;
            const int frames = int(t * 30.0f + 0.5f);
            for (int k = 0; k < frames; ++k) gb.anim.update(1.0f / 30.0f, pose, talk > 0.5f);
            g_guide_bodies.push_back(gb);
            ++placed;
        }
        if (placed) {
            const float from[3] = {g_camera.x, g_camera.y, g_camera.z};
            publish_creatures(0.0f, from);
        }
    }

    // --talk <conversation> [line] (ADR-022): a conversation open in the
    // still -- spoken by the nearest npc in shot (put one there with
    // --creature hermit 2.5), else at the camera -- on its 1-based line.
    // With --ui "dialogue.update(false)" the panel is drawn.
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t tp = cl.find("--talk ");
        if (tp != std::string::npos) {
            char cid[64] = {};
            int line = 1;
            if (std::sscanf(cl.c_str() + tp + 7, "%63s %d", cid, &line) >= 1) {
                float at[3] = {g_camera.x, g_camera.y, g_camera.z};
                uint32_t who = 0;
                float bd = 1e30f;
                if (g_creatures_ok)
                    for (const engine::mobs::Mob& m : g_creatures.live()) {
                        if (!g_creature_table.kinds[size_t(m.kind)].npc) continue;
                        const float d = std::hypot(m.pos[0] - at[0], m.pos[2] - at[2]);
                        if (d < bd) { bd = d; who = m.id; }
                    }
                std::string why;
                if (!talk_start(1, cid, who, at, why)) std::fprintf(stderr, "--talk: %s\n", why.c_str());
                for (int i = 1; i < line && talk_open(); ++i) talk_next();
            }
        }
    }

    // --ui "<lua>": bring the UI up, run the code against it (say,
    // menu.open()) and draw it into the still -- the one way to check a
    // document without a person at the window. Without it a shot holds
    // no UI at all.
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t ui = cl.find("--ui ");
        if (ui != std::string::npos) {
            std::string code;
            size_t p = cl.find_first_not_of(" 	", ui + 5);
            if (p != std::string::npos && cl[p] == '"') {
                const size_t e = cl.find('"', p + 1);
                code = cl.substr(p + 1, e == std::string::npos ? std::string::npos : e - p - 1);
            } else if (p != std::string::npos) {
                code = cl.substr(p, cl.find_first_of(" 	", p) - p);
            }
            g_display.forced = true;   // the still's size is the command line's
            setup_ui(hwnd);
            // A still is ONE capture: a map still painting when it is
            // taken is a still of no map. The paint is the map's own
            // worker, so this is its wait (a second or so, once).
            if (code.find("map.") != std::string::npos) wait_map_paint();
            if (g_ui.ready()) {
                g_ui.run(code);
                for (int k = 0; k < 4; ++k) g_ui.update(0.25f);   // past the panel's refresh
                g_renderer.set_capture_overlay(true);
            }
        }
    }

    // --particle-burst: throw a burst of wood chips in front of the
    // camera and let the still's own warm-up frames fly them.
    //
    // A still cannot show this for the reason --trample cannot show a
    // trail: the thing is MOTION, and nothing moves during a capture.
    // The trample map holds its path down every frame; particles cannot
    // -- re-emitting would stack sixteen bursts instead of flying one --
    // so the clock is what is held open instead. The sixteen frames TAA
    // needs to converge each step the simulation by the override below,
    // which is the only moving part of this.
    if (std::string(cmdline ? cmdline : "").find("--emitter-cycle") != std::string::npos)
        g_emitter_cycle = true;
    {
        const std::string cm(cmdline ? cmdline : "");
        const size_t ea = cm.find("--emitter-at ");
        if (ea != std::string::npos &&
            std::sscanf(cm.c_str() + ea + 13, "%f %f %f", &g_emitter_at[0],
                        &g_emitter_at[1], &g_emitter_at[2]) == 3)
            g_emitter_at_set = true;
    }
    // --translucent-test (docs/adr-013 phase 1). FOUR subjects, because
    // each claim needs one that is in shot and none of them can share
    // -- the blend and the soft rim want an element in open air, the
    // haze wants the SAME row far off, and the depth test wants one
    // behind real ground. A guard can only see what is in shot.
    if (std::string(cmdline ? cmdline : "").find("--translucent-test") != std::string::npos) {
        g_trans_test = true;
        // Layer C off, for --particle-burst's reason: the ambient field
        // draws on the same target, moves on the weather's own clock
        // (which a frozen simulation does not stop), and would land on
        // the drift floor of every pair here.
        g_renderer.set_ambient_field(false);
        // THE WEATHER IS PINNED AND THE CLOUDS ARE OFF, or this mode
        // measures them. The first run of it read a drift floor of
        // 74,090 pixels over 8 levels between two captures of one
        // scene with nothing changed -- swaying grass under moving
        // cloud -- which is far more than the elements are worth, and
        // every threshold here is a ratio against that floor. The same
        // move --build-test 31c had to make, for the same reason.
        g_renderer.set_clouds(false);
        g_world.weather().set_wind(0.0f);
        // AND THE EXPOSURE IS PINNED, which it was not and should have
        // been from the first line of this mode. Every check here is a
        // count of changed pixels against a drift floor, and a layer
        // big enough to move the METER moves EVERY pixel -- so "the
        // pass drew" and "an element behind the ground is not drawn"
        // stop measuring the pass and start measuring auto-exposure.
        // It bit the moment the elements grew: the buried box read
        // 1,368 changed against a floor of 82 with nothing drawn
        // anywhere near it, because entire 160-pixel rows at the top
        // of the frame had shifted together. ADR-008's particle-light
        // check records the same trap; this is the third time.
        g_renderer.set_ev100_fixed(13.5f);
        // The sorted list is copied back for the guard (phase 2). The
        // pixels cannot see a sort: drift between two captures of one
        // scene is far larger than two elements swapping order.
        g_renderer.set_translucent_readback(true);
        // AND THE FOG IS TURNED UP, which is the guard asking its
        // question where the answer exists -- the same move
        // --particle-burst makes when it shoots its additive pair at
        // night. A pale grey element seen through a pale grey haze
        // barely changes when the haze is switched off: at the
        // authored density the far subject moved 1.84 levels against
        // 3.77 of drift, which is no measurement at all. At 8x, the
        // air over 242 m takes most of the element and the air over
        // 7 m takes almost none, which is exactly the claim -- that
        // the pass hazes each element at ITS OWN distance.
        //
        // 3x and not 8x: at 8 the far element is as foggy as the
        // background it stands against, so it goes invisible and takes
        // the measurement with it -- the scanline's peak fell from 99
        // levels to 48 and the "drew" margin with it. Turning the
        // subject up is right; turning it up until it drowns is not.
        // The fog is NOT turned up. 8x and 3x were both tried, to give
        // the haze check below a signal; neither did, and both cost
        // the other three checks real contrast -- the soft scanline's
        // peak fell from 99 levels to 63. Turning a subject up is
        // right; turning it up for a measurement that still does not
        // come out leaves only a distorted subject.
        // FLOWN for the first capture, not frozen. An element fades IN
        // over the first tenth of its life, so one emitted and never
        // stepped has zero coverage: the pass would be measured drawing
        // nothing and the measurement would be RIGHT. Sixteen frames at
        // 1/60 is 0.27 s -- past the fade, and barely any travel at
        // vapour's 0.5-1.2 m/s. The comparison captures freeze it.
        // 1/10 AND NOT 1/60, and the premise is what changed rather
        // than the threshold. Sixteen warm-up frames at 1/60 is 0.27 s,
        // which WAS past the fade when the fade was a tenth of life and
        // an element was born full size. It is neither now: the fade is
        // a quarter and the card is born at 0.30x and takes 1.6 s to
        // reach the growth curve, so at 0.27 s the subjects were drawn
        // at a THIRD of their size -- a ninth of the area -- and "the
        // pass drew" fell under its own drift floor. 1.6 s of warm-up
        // puts them past both.
        //
        // The subjects can afford to age because `vapour` barely moves:
        // its speed was dropped to 0.05-0.15 m/s for exactly this (it
        // is a row the guard throws and nothing else uses). A subject
        // that aged AND travelled would leave its measuring box, and
        // the sorting pair -- two elements on one ray, overlapping on
        // screen -- would come apart.
        g_renderer.set_post_dt_override(1.0f / 10.0f);
        float fwd[3], right[3], up[3];
        g_camera.basis(fwd, right, up);
        const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
        // How far the ground is straight ahead decides where every
        // subject goes: one placed past the terrain would be measured
        // as correctly invisible, which is a true answer to the wrong
        // question.
        float ahead[3] = {0, 0, 0}, ahead_d = 0.0f;
        const bool got = g_world.aim_terrain(eye, fwd, 400.0f, ahead, ahead_d);
        g_trans_near_d = got ? (ahead_d * 0.15f < 8.0f ? ahead_d * 0.15f : 8.0f) : 8.0f;
        for (int k = 0; k < 3; ++k) g_trans_near[k] = eye[k] + fwd[k] * g_trans_near_d;
        g_trans_emit_near = g_renderer.emit_particles("vapour", g_trans_near, up);
        // THE FAR SUBJECT MUST STAND AGAINST TERRAIN, as the near
        // one does. Walking the ray UP towards the horizon put it over
        // the SKYLINE, and a pale grey element against pale grey sky
        // contributes nothing a pixel count can see: measured at 242 m
        // and again at 151 m, its own contribution came out BELOW the
        // drift in its own box. The air pulls a thing towards the
        // sky's colour, so a measurement of the air only exists where
        // the thing is not already that colour. Scan DOWNWARD instead
        // and take the FURTHEST real ground -- the longest sight line
        // in the frame that still ends on something dark.
        float far_dir[3] = {fwd[0], fwd[1], fwd[2]};
        g_trans_far_d = 60.0f;
        {
            float best = 0.0f;
            for (int s2 = 0; s2 < 10; ++s2) {
                const float ny = 0.04f - 0.06f * float(s2);
                float d2[3];
                // OFF TO THE RIGHT as well as down. Scaled 12x to be
                // measurable at all, this subject is 173 pixels across,
                // and in the middle of the frame it swallowed the
                // BURIED element's measuring box -- 86 pixels where the
                // bar is 40, with the depth test working perfectly. The
                // sorting pair has the left, so this takes the right
                // and the centre is left to the ground subjects.
                for (int k = 0; k < 3; ++k)
                    d2[k] = fwd[k] + up[k] * ny * v.tan_half_fov +
                            right[k] * 0.52f * v.tan_half_fov;
                const float dl = std::sqrt(d2[0] * d2[0] + d2[1] * d2[1] + d2[2] * d2[2]);
                for (int k = 0; k < 3; ++k) d2[k] /= dl;
                float h2[3]; float hd = 0.0f;
                if (g_world.aim_terrain(eye, d2, 600.0f, h2, hd) && hd > best && hd < 500.0f) {
                    best = hd;
                    for (int k = 0; k < 3; ++k) far_dir[k] = d2[k];
                }
            }
            if (best > 40.0f) g_trans_far_d = best * 0.75f;
        }
        for (int k = 0; k < 3; ++k)
            g_trans_far[k] = eye[k] + far_dir[k] * g_trans_far_d + up[k] * 2.0f;
        // ...AND SCALED UP, because a 1.4 m element at 242 m is under
        // three pixels across and an honestly far subject would be an
        // unmeasurable one. 12x makes it 10-17 m, which is some thirty
        // pixels there -- enough to measure and not so big that it
        // behaves like a different thing.
        //
        // SCALING IT BY THE FULL DISTANCE RATIO (35x) WAS WORSE, and
        // the way it failed is the point: at 28-49 m across, an
        // element lifted 2 m off the ground is mostly UNDERGROUND, so
        // the depth test discarded it and the far subject's own
        // contribution measured NEGATIVE -- below the drift in its own
        // box. The lift has to go with the size.
        // ...AND THE SCALE GOES WITH THE DISTANCE, because a constant
        // one is a constant only in metres. 12x was chosen for a
        // subject 242 m off, where it is some thirty pixels; the
        // search only reaches ground as far as the vantage has ground,
        // and at the default --shot camera that is 36 m, where the
        // same 12x is 232 PIXELS OF RADIUS -- a third of the frame,
        // with three other subjects in it. It swallowed the buried
        // element's box and the depth-test check went red with the
        // depth test working. Divided by the distance it is ~60 px
        // wherever the ground turns out to be, which is what the 12x
        // was for, and the frame has room for four subjects again.
        const float fscale = (std::min)(12.0f, (std::max)(1.0f, g_trans_far_d / 12.0f));
        g_trans_far_size = 1.1f * fscale;
        for (int k = 0; k < 3; ++k) g_trans_far[k] += up[k] * (g_trans_far_size * 0.6f);
        g_trans_emit_far =
            g_renderer.emit_particles("vapour", g_trans_far, up, 0.15f * fscale, fscale);
        // THE SORTING PAIR (phase 2), off to one side so it does not
        // sit on the subjects above. Two elements on ONE ray at
        // different depths, overlapping exactly on screen, the far one
        // scaled to the same angular size -- and emitted NEAR FIRST,
        // which is the order that makes pool order WRONG. The near one
        // is dark and the far one pale, so the error has a direction:
        // drawn correctly the dark one is on top and the overlap is
        // darker, while pool order paints the pale one last.
        {
            float d3[3];
            for (int k = 0; k < 3; ++k) d3[k] = fwd[k] - right[k] * 0.45f * v.tan_half_fov;
            const float dl3 = std::sqrt(d3[0] * d3[0] + d3[1] * d3[1] + d3[2] * d3[2]);
            for (int k = 0; k < 3; ++k) d3[k] /= dl3;
            for (int k = 0; k < 3; ++k) {
                g_trans_pair_near[k] = eye[k] + d3[k] * kTransPairNear;
                g_trans_pair_far[k] = eye[k] + d3[k] * kTransPairFar;
            }
            const float ratio = kTransPairFar / kTransPairNear;
            // NEAR FIRST: the ring hands out slots in emit order, so
            // this is what puts the pool in the wrong order and gives
            // the sort something to undo.
            // TIGHT bursts: the two have to land on top of each other
            // on screen, and the row's own 0.15 m scatter at 5 m is
            // degrees of arc.
            //
            // PALE NEAR AND DARK FAR, and WHICH WAY ROUND IS NOT
            // ARBITRARY -- it is what makes the unsorted order wrong,
            // and the first version had it backwards. An unsorted list
            // follows the GATHER, which walks the pool in index order,
            // and a kind's slice position is its order in
            // particles.json -- NOT the order the bursts were emitted
            // in, which is what I assumed. `vapour` is declared first,
            // so its entries come first either way; putting the pale
            // `vapour` NEAR therefore makes pool order draw near-first,
            // which is exactly wrong, and leaves the sort something to
            // undo. With it the other way the unsorted list was already
            // back to front by accident and the check could not fail:
            // 9,099 pixels darker against the mutant's 8,579, which is
            // drift and nothing else.
            //
            // So: correct (sorted) paints the pale near element LAST
            // and the overlap is LIGHTER; pool order paints the dark
            // far one last and it comes out darker.
            g_renderer.emit_particles("vapour", g_trans_pair_near, up, 0.03f);
            g_renderer.emit_particles("vapour_dark", g_trans_pair_far, up, 0.03f * ratio, ratio);
        }
        if (got) {
            // Straddling the ground: the soft intersection's subject.
            for (int k = 0; k < 3; ++k) g_trans_ground[k] = ahead[k];
            g_trans_emit_ground = g_renderer.emit_particles("vapour", g_trans_ground, up);
            // ...and one well BEHIND it, which must not be drawn at
            // all. This is the depth test on its own, with no geometry
            // to reason about: a subject that is simply not there.
            // NINE METRES STRAIGHT DOWN, and the depth was never the
            // problem. This check went red at 86 pixels against a
            // threshold of 40 once elements grew with age (ADR-014's
            // plume wants that), and two goes at moving the subject
            // made it 351 and then 1222 -- because the contaminant was
            // not near it, it was the FAR subject, scaled by a
            // CONSTANT 12x and therefore 232 pixels of radius at a
            // vantage whose ground is 36 m off. The fix is where the
            // fault is, above: the far subject is sized by its own
            // distance now. A SUBJECT HAS TO BE ALONE IN ITS BOX, and
            // in a frame with four of them "alone" is arithmetic on
            // their projected radii -- which is why the box is printed.
            //
            // EIGHTEEN metres, not nine, and that too is arithmetic
            // rather than taste: nine put the box 122 pixels from the
            // near subject's centre, and the near subject -- 1.4 m at
            // 6.9 m -- has a radius of 154. The box needs 154 + its
            // own 22 between the two centres, which at this vantage is
            // about 13 m; 18 leaves a margin for a camera that is not
            // this one.
            for (int k = 0; k < 3; ++k)
                g_trans_buried[k] = ahead[k] - up[k] * g_trans_buried_m;
            // THE MUTANT KEEPS THE SCREEN POSITION, which is the whole
            // difference between a mutant with teeth and one without.
            // It used to put the subject the same distance ABOVE the
            // ground, which moves its box to the other side of the
            // frame -- somewhere brighter, with its own drift floor --
            // and a pale element over sunlit grass there changed 131
            // pixels against a floor of 131. The check passed with the
            // depth test mutated, which is no check at all.
            //
            // A quarter of the way along the SAME ray from the eye is
            // the same pixel, the same drift floor, and unarguably in
            // open air: if the pass draws at all it must be seen, and
            // four times nearer it is four times across.
            if (g_trans_buried_up)
                for (int k = 0; k < 3; ++k)
                    g_trans_buried[k] = eye[k] + (g_trans_buried[k] - eye[k]) * 0.25f;
            g_trans_emit_buried = g_renderer.emit_particles(
                "vapour", g_trans_buried, up, 0.15f * g_trans_buried_scale, g_trans_buried_scale);
            g_trans_ground_ok = true;
        }
    }
    if (std::string(cmdline ? cmdline : "").find("--particle-burst") != std::string::npos) {
        g_particle_burst = true;
        // THE WEATHER IS PINNED, as --build-test pins it and for its
        // reason: on automatic weather it is a function of the world and
        // the clock, and once the spawn moved (v27-v30) the default
        // still came up in a DOWNPOUR -- storm 0.81, rain 0.84 -- where
        // two-to-nine-centimetre chips are lost among the streaks and
        // the streaks themselves move between captures. Both of this
        // mode's "on the screen" checks went red for nothing to do with
        // particles. Unless the command line asked for weather of its
        // own, which it is then the caller's job to read.
        {
            const std::string cl = cmdline ? cmdline : "";
            if (cl.find("--sea-state") == std::string::npos && cl.find("--rain") == std::string::npos &&
                cl.find("--wind") == std::string::npos) {
                g_world.set_sea_state(0.0f);
                g_renderer.set_rain_on(false);
            }
        }
        // THE AMBIENT FIELD IS OFF FOR THIS, in every capture. Layer C
        // is drawn on the same two targets as the bursts and it MOVES
        // between captures (it runs off the weather's clock, which the
        // burst's frozen simulation does not stop), so its motes land
        // on the drift floor of every pair here: the chips' count went
        // 155 -> 500 the day pollen arrived, for nothing to do with
        // chips. This mode measures the ballistic layer; layer C has
        // `--ambient-test`.
        // 1/20 s a frame over sixteen frames is 0.8 s of flight: long
        // enough for a chip thrown at 2-4 m/s to arc and fall, and
        // tuned so the burst is still IN FRAME when the still is
        // taken. 1/12 was tried for on_hit's sake and the chips landed
        // out of view: the pixel count fell from 204 to 6.
        g_renderer.set_post_dt_override(1.0f / 20.0f);
        g_renderer.set_particle_readback(true);
        g_renderer.set_ambient_field(false);
        float fwd[3], right[3], up[3];
        g_camera.basis(fwd, right, up);
        const float at[3] = {g_camera.x + fwd[0] * 2.5f, g_camera.y + fwd[1] * 2.5f,
                             g_camera.z + fwd[2] * 2.5f};
        // Back towards the camera and up, as chips come off an axe.
        const float dir[3] = {-fwd[0] + up[0] * 1.2f, -fwd[1] + up[1] * 1.2f,
                              -fwd[2] + up[2] * 1.2f};
        g_particle_emitted = g_renderer.emit_particles("wood_chip", at, dir);
        // ...and a spark burst beside it, so the ADDITIVE pass is
        // covered too. Sparks otherwise come only from spark_frame,
        // which a capture never runs -- they would be exactly as
        // unverifiable as the chips were before this mode existed.
        // Several bursts, and CLOSER THAN THE CHIPS, because this
        // burst is the additive pass's only subject and a spark is one
        // to two centimetres across: at the chips' 2.5 m that is a
        // two-pixel dot, and seventy of them come to fewer pixels than
        // two captures of a windy wood differ by on their own (113
        // against a drift floor of 68). At 1.1 m each is four times
        // the area and the margin is an order of magnitude. A fire
        // throws sparks continuously and you stand next to one, so
        // this is not a contrived distance.
        //
        // AND A METRE LOW, because a spark RISES -- buoyancy over drag
        // is about 1 m/s -- and the still flies the burst 0.8 s before
        // the night pair freezes it. Thrown 0.25 m under the view line
        // they were a metre over it by then, at 1.1 m distance above
        // the top of the frame, and the check read 70 pixels against a
        // bar of 250 with the additive pass working: what was left in
        // shot was the light shower's few sparks on the ground below.
        // A metre down, they rise INTO the middle of the frame.
        const float sat[3] = {g_camera.x + fwd[0] * 1.1f,
                              g_camera.y + fwd[1] * 1.1f - 1.0f,
                              g_camera.z + fwd[2] * 1.1f};
        const float sup[3] = {0.0f, 1.0f, 0.0f};
        for (int b = 0; b < 64; ++b) {
            const int n = g_renderer.emit_particles("spark", sat, sup);
            g_particle_emitted += n;
            g_particle_sparks += n;
        }
        // There WAS a dust burst in front of the camera here, to give
        // the `cloud` draw mode a subject of its own at a size the eye
        // could judge. The dust is gone (it never convinced anybody:
        // see felling.cpp) and the draw mode is in the engine with
        // nothing using it, so there is nothing to photograph. Put a
        // subject back here the day a kind draws as a cloud again --
        // a guard can only see what is in shot.

        // ...and bursts thrown at GROUND THAT IS ACTUALLY THERE, which
        // is what the first version of this got wrong. It threw a burst
        // straight down from the camera's own height and called the
        // chain unverified when nothing landed -- but the default
        // vantage stands 22 m over the spawn, so those chips were still
        // 16 m up when the still was taken. The window is 0.8 s by
        // construction (the burst must stay in frame), so a landing has
        // to be arranged in SPACE rather than waited for in time: find
        // the ground and throw from just above it.
        //
        // Nearest in-frame ground first, marched down the screen's
        // centre column from the bottom edge up -- looking down from a
        // height, the bottom of the frame is the near ground. The site
        // must also be inside the near field's 128 x 64 x 128 m volume,
        // since that is the only thing a particle collides against
        // (sample_env), so a hit further off would not land either.
        float land[3] = {0, 0, 0};
        bool landed = false, in_frame = false;
        // From low in the frame upward, so the NEAREST ground wins:
        // that is what keeps the dust big enough to see and inside the
        // near field's volume. Starting the scan higher was tried and
        // is worse -- at the spawn vantage it moved the site from 15 m
        // out to 26, where grass hides the puffs entirely.
        for (int s = 0; s < 7 && !landed; ++s) {
            const float ny = -0.92f + 0.13f * float(s);
            float d[3];
            for (int k = 0; k < 3; ++k)
                d[k] = fwd[k] + up[k] * ny * v.tan_half_fov;
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (int k = 0; k < 3; ++k) d[k] /= dl;
            const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
            float hit[3], dist = 0.0f;
            if (g_world.aim_terrain(eye, d, 55.0f, hit, dist) && dist > 1.0f) {
                for (int k = 0; k < 3; ++k) land[k] = hit[k];
                landed = in_frame = true;
            }
        }
        // No ground in frame within the volume (a view out over the sea,
        // or straight at the sky): fall back to the ground under the
        // camera. The chain is then still exercised -- the readback is
        // what sees it -- but out of shot, and the report says so.
        if (!landed) {
            const float gy = g_world.ground_below(g_camera.x, g_camera.z, g_camera.y);
            if (gy < g_camera.y - 0.5f && gy > g_camera.y - 28.0f) {
                land[0] = g_camera.x; land[1] = gy; land[2] = g_camera.z;
                landed = true;
            }
        }
        if (landed) {
            // THREE bursts, ~25 chips, because on_hit is a 0.25 chance
            // a chip: one burst of eight leaves a one-in-twelve run
            // with no puff at all, which is a flaky assertion, and
            // twenty-five leaves one in a thousand. 0.9 m up is a fifth
            // of a second's fall, well inside the window.
            const float dat[3] = {land[0], land[1] + 0.9f, land[2]};
            const float ddir[3] = {0.0f, -1.0f, 0.0f};
            for (int b = 0; b < 3; ++b)
                g_particle_emitted += g_renderer.emit_particles("wood_chip", dat, ddir);

            // ...AND A SHOWER OF SPARKS OVER THE SAME GROUND, which is
            // the group light's own subject (ADR-008 decision 7). A
            // guard can only see what is in shot, and the near-camera
            // spark burst above is 22 m in the air at the default
            // vantage: it lights nothing anyone can measure. These are
            // 0.6 m over real ground, so the pool of light they cast
            // IS the measurement -- the sparks themselves are drawn
            // identically with the light on or off, so what differs
            // between the two captures is only the illumination.
            const float lat[3] = {land[0], land[1] + 0.6f, land[2]};
            const float lup[3] = {0.0f, 1.0f, 0.0f};
            for (int b = 0; b < 40; ++b) {
                const int n = g_renderer.emit_particles("spark", lat, lup, 0.35f);
                g_particle_emitted += n;
                g_particle_sparks += n;
            }
            for (int k = 0; k < 3; ++k) g_particle_lit[k] = lat[k];
            g_particle_lit_ok = in_frame;
        }
        g_particle_landed = landed;
        g_particle_in_frame = in_frame;
        for (int k = 0; k < 3; ++k) g_particle_land[k] = land[k];
        for (int k = 0; k < 3; ++k) g_particle_at[k] = at[k];
    }

    // --dig-row: before the still, one aimed dig of every size, left to
    // right across the view at 60% of its height (smallest on the left),
    // through the same GameWorld::dig_aimed the right mouse uses.
    // <shot>.dig.txt says where each landed and what it wrote.
    if (std::string(cmdline ? cmdline : "").find("--dig-row") != std::string::npos) {
        const std::string dp = shot_path + ".dig.txt";
        FILE* df = std::fopen(dp.c_str(), "w");
        float fwd[3], right[3], up[3];
        g_camera.basis(fwd, right, up);
        const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
        if (df) std::fprintf(df, "aimed digs from (%.2f, %.2f, %.2f) yaw %.3f pitch %.3f\n",
                             eye[0], eye[1], eye[2], g_camera.yaw, g_camera.pitch);
        for (int i = 0; i < kDigSizes; ++i) {
            const float px = g_res_w * (0.08f + 0.84f * float(i) / float(kDigSizes - 1));
            const float py = g_res_h * 0.6f;
            const float nx = (px / g_res_w) * 2.0f - 1.0f, ny = 1.0f - (py / g_res_h) * 2.0f;
            float d[3];
            for (int k = 0; k < 3; ++k)
                d[k] = fwd[k] + right[k] * nx * v.tan_half_fov * v.aspect + up[k] * ny * v.tan_half_fov;
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (int k = 0; k < 3; ++k) d[k] /= dl;
            const engine::GameWorld::AimedDig r = g_world.dig_aimed(eye, d, kDigReach, kDigRadii[i]);
            // What the ray sees now: a dig must have moved the surface
            // back along it, by about the radius.
            float after[3], dist_after = -1.0f;
            g_world.aim_terrain(eye, d, kDigReach, after, dist_after);
            if (df) {
                if (!r.hit) std::fprintf(df, "r %.2f m: pixel (%.0f, %.0f) no ground within %.0f m\n",
                                         kDigRadii[i], px, py, kDigReach);
                else std::fprintf(df, "r %.2f m: pixel (%.0f, %.0f) hit at %.2f m (%.2f, %.2f, %.2f), "
                                      "centre (%.2f, %.2f, %.2f), %zu voxels, %.2f ms; "
                                      "the ray now meets ground at %.2f m (+%.2f)\n",
                                  kDigRadii[i], px, py, r.dist, r.hit_pos[0], r.hit_pos[1], r.hit_pos[2],
                                  r.centre[0], r.centre[1], r.centre[2], r.voxels, r.ms,
                                  dist_after, dist_after - r.dist);
            }
        }
        if (df) std::fclose(df);
    }

    // --dig-tunnel: a shaft 6 m down at the camera's x, z (2.5 m radius),
    // then a tunnel 22 m along the camera's heading from its floor (1.4 m
    // radius), and the camera moved into the shaft, at eye height off its
    // floor, looking down the tunnel. The scene for light under the
    // ground: sky down the shaft, dark along the tunnel. With --tunnel-up
    // it looks up the shaft instead.
    //
    // --tunnel-len <m> and --tunnel-r <m> its length (22) and radius
    // (1.4); --tunnel-ramp a ramp in from the surface instead of the
    // shaft (walking in from outside: the mouth's light is the open
    // horizon, not a well); --tunnel-inward looks further in, not back;
    // --tunnel-depth <m> how far under the ground its floor is (6).
    if (std::string(cmdline ? cmdline : "").find("--dig-tunnel") != std::string::npos) {
        const std::string tcl = cmdline;
        auto tnum = [&](const char* name, float def) {
            const size_t a = tcl.find(name);
            return a == std::string::npos ? def : float(std::atof(tcl.c_str() + a + std::strlen(name)));
        };
        const float len = tnum("--tunnel-len ", 22.0f), rad = tnum("--tunnel-r ", 1.4f);
        const bool ramp = tcl.find("--tunnel-ramp") != std::string::npos;
        const float x0 = g_camera.x, z0 = g_camera.z;
        const float h0 = g_world.ground().height(x0, z0);
        const float fx = std::sin(g_camera.yaw), fz = std::cos(g_camera.yaw);
        const float floor_y = h0 - tnum("--tunnel-depth ", 6.0f);
        g_tunnel.dug = true;
        g_tunnel.x0 = x0; g_tunnel.z0 = z0; g_tunnel.fx = fx; g_tunnel.fz = fz;
        g_tunnel.floor_y = floor_y; g_tunnel.h0 = h0;
        if (ramp) {
            // 20 m down from the surface, its floor meeting the tunnel's.
            const float slope = (h0 - floor_y) / 20.0f;
            for (int k = -24; k <= 0; ++k)
                g_world.dig(x0 + fx * float(k), floor_y + rad * 0.65f - slope * float(k), z0 + fz * float(k),
                               rad, -4.0f, 1);
        } else {
            for (int k = 0; k <= 4; ++k) g_world.dig(x0, h0 - 1.5f * float(k), z0, 2.5f, -4.0f, 1);
        }
        for (int k = 0; k <= int(len); ++k)
            g_world.dig(x0 + fx * float(k), floor_y + rad * 0.65f, z0 + fz * float(k), rad, -4.0f, 1);
        g_camera.x = x0 - fx * 1.0f;
        g_camera.z = z0 - fz * 1.0f;
        g_camera.y = floor_y + 1.6f;
        g_camera.pitch = std::string(cmdline).find("--tunnel-up") != std::string::npos ? 1.2f : -0.05f;
        // --tunnel-in <m>: stand that far down the tunnel, looking back
        // at its mouth and the lit shaft.
        const size_t ti = std::string(cmdline).find("--tunnel-in ");
        if (ti != std::string::npos) {
            const float m = float(std::atof(cmdline + ti + 12));
            g_camera.x = x0 + fx * m;
            g_camera.z = z0 + fz * m;
            g_camera.y = floor_y + 1.4f;
            if (tcl.find("--tunnel-inward") == std::string::npos) g_camera.yaw += 3.14159265f;
            g_camera.pitch = 0.0f;
        }
        fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
        if (FILE* tf = std::fopen((shot_path + ".tunnel.txt").c_str(), "w")) {
            std::fprintf(tf, "%s at (%.1f, %.1f, %.1f), 6 m deep; tunnel heading (%.2f, %.2f), %.0f m, radius %.1f m; "
                             "camera (%.2f, %.2f, %.2f) yaw %.3f pitch %.3f\n",
                         ramp ? "ramp" : "shaft", x0, h0, z0, fx, fz, len, rad, g_camera.x, g_camera.y, g_camera.z,
                         g_camera.yaw, g_camera.pitch);
            std::fclose(tf);
        }
    }

    // --dig-burst <n>: a player hammering one spot with small digs --
    // n aimed digs at radii 0.5, 0.75, 1 and 1.5 m in turn, scattered
    // over +-90 px round 60% down the middle of the view by a fixed
    // sequence, so a still of what repeated small edits leave is
    // repeatable. Pair with --mesh-debug 1 to see the skirt curtain.
    // --dig-burst-r <m> digs every one at that radius instead: 0.5 is a
    // pick's swing (a tool's dig.radius_m).
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t at = cl.find("--dig-burst ");
        const size_t at_r = cl.find("--dig-burst-r ");
        const float one_r = at_r != std::string::npos ? float(std::atof(cl.c_str() + at_r + 14)) : 0.0f;
        if (at != std::string::npos) {
            const int n = std::atoi(cl.c_str() + at + 12);
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
            const float radii[4] = {0.5f, 0.75f, 1.0f, 1.5f};
            uint32_t h = 0x2545F491u;
            int hits = 0;
            for (int i = 0; i < n; ++i) {
                h = h * 1664525u + 1013904223u;
                const float jx = (float(h >> 8) / 16777216.0f - 0.5f) * 180.0f;
                h = h * 1664525u + 1013904223u;
                const float jy = (float(h >> 8) / 16777216.0f - 0.5f) * 180.0f;
                const float px = 0.5f * g_res_w + jx, py = 0.6f * g_res_h + jy;
                const float nx = (px / g_res_w) * 2.0f - 1.0f, ny = 1.0f - (py / g_res_h) * 2.0f;
                float d[3];
                for (int k = 0; k < 3; ++k)
                    d[k] = fwd[k] + right[k] * nx * v.tan_half_fov * v.aspect + up[k] * ny * v.tan_half_fov;
                const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) d[k] /= dl;
                if (g_world.dig_aimed(eye, d, kDigReach, one_r > 0.0f ? one_r : radii[i & 3]).dug) ++hits;
            }
            if (FILE* bf = std::fopen((shot_path + ".dig.txt").c_str(), "a")) {
                std::fprintf(bf, "burst: %d of %d small digs landed, %zu edited voxels in all\n", hits, n,
                             g_world.edits().edited_voxels());
                std::fclose(bf);
            }
        }
    }

    // --dig-pit x z half depth [r]: a pit dug the way a player with a
    // pick clears one -- every rock lattice point in a square of half
    // width `half` round (x, z), a layer at a time from the ground down
    // to `depth` under it, each a dig of radius r (0.5 by default; a
    // pick's dig.radius_m). What a pick leaves is judged on this, not on
    // --dig-burst, which digs shafts.
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t at = cl.find("--dig-pit ");
        if (at != std::string::npos) {
            float px = 0.0f, pz = 0.0f, half = 1.0f, depth = 1.0f, pr = 0.5f;
            const int got = std::sscanf(cl.c_str() + at + 10, "%f %f %f %f %f", &px, &pz, &half, &depth, &pr);
            if (got >= 4) {
                const float vox = engine::kEditVoxel;
                const int x0 = int(std::floor((px - half) / vox)), x1 = int(std::ceil((px + half) / vox));
                const int z0 = int(std::floor((pz - half) / vox)), z1 = int(std::ceil((pz + half) / vox));
                // From the HIGHEST ground over the square, as a player
                // clears a pit on a slope: from the centre's height, the
                // uphill layer was never dug and the still judged that.
                float top = -1.0e30f;
                for (int vz = z0; vz <= z1; ++vz)
                    for (int vx = x0; vx <= x1; ++vx) {
                        const float gx = float(vx) * vox, gz = float(vz) * vox;
                        top = (std::max)(top, g_world.ground_below(gx, gz, g_world.ground().height(gx, gz) + 30.0f, false));
                    }
                const int y1 = int(std::floor(top / vox)), y0 = int(std::ceil((top - depth) / vox));
                int digs = 0;
                for (int vy = y1; vy >= y0; --vy)
                    for (int vz = z0; vz <= z1; ++vz)
                        for (int vx = x0; vx <= x1; ++vx) {
                            const float wx = float(vx) * vox, wy = float(vy) * vox, wz = float(vz) * vox;
                            if (g_world.edited_density(wx, wy, wz) < 0.0f) continue;   // air already
                            if (g_world.dig(wx, wy, wz, pr, -4.0f, 1)) ++digs;
                        }
                // BIOMES_PIT_DUMP=<path>: the lattice round the pit as it
                // ends up ("i j k value", edits and field alike) -- what
                // an offline surface nets replica reads to find which
                // cells make a bad triangle.
                if (const char* dump = std::getenv("BIOMES_PIT_DUMP")) {
                    if (FILE* df = std::fopen(dump, "w")) {
                        for (int vz = z0 - 4; vz <= z1 + 4; ++vz)
                            for (int vy = y0 - 3; vy <= y1 + 4; ++vy)
                                for (int vx = x0 - 4; vx <= x1 + 4; ++vx)
                                    std::fprintf(df, "%d %d %d %.6f\n", vx, vy, vz,
                                                 double(g_world.edited_density(float(vx) * vox, float(vy) * vox,
                                                                                  float(vz) * vox)));
                        std::fclose(df);
                    }
                }
                if (FILE* bf = std::fopen((shot_path + ".dig.txt").c_str(), "a")) {
                    std::fprintf(bf, "pit: %d digs of %.2f m over %.1f m square, %.1f m deep under %.2f; %zu edited voxels\n",
                                 digs, double(pr), 2.0 * half, double(depth), double(top), g_world.edits().edited_voxels());
                    std::fclose(bf);
                }
            }
        }
    }

    // --put <piece> x z [yaw deg] (any number): a piece stood on the
    // edited ground at (x, z) for the still, as if it had been built --
    // its light lit with it. What a still of a campfire needs, with
    // --burn to set it going.
    if (g_build_ok) {
        const std::string cm(cmdline ? cmdline : "");
        bool put = false;
        for (size_t pp = cm.find("--put "); pp != std::string::npos; pp = cm.find("--put ", pp + 6)) {
            char pid[64] = {};
            float px = 0.0f, pz = 0.0f, pyaw = 0.0f, py = 0.0f;
            // An optional FIFTH number is a height, absolute: what a roof
            // on top of walls needs. Without it, on the edited ground.
            const int got = std::sscanf(cm.c_str() + pp + 6, "%63s %f %f %f %f", pid, &px, &pz, &pyaw, &py);
            if (got < 3) continue;
            const int pt = g_pieces.find(pid);
            if (pt < 0) continue;
            // A RAFT (ADR-023) is launched, not placed: on the water at
            // (x, z), heading yaw. `--raft-board [ladder]` puts the
            // player at its tiller with the sail at that rung (4, full,
            // unless given) -- what a still of the wind panel needs.
            if (g_pieces[pt].is_vessel()) {
                const float wpos[3] = {px, raft_sea_level(), pz};
                const uint32_t rid = g_rafts.add(pt, wpos, pyaw * 0.01745329f);
                const size_t rb = cm.find("--raft-board");
                if (rid && rb != std::string::npos) {
                    int lad = 4;
                    std::sscanf(cm.c_str() + rb + 12, "%d", &lad);
                    g_walk = true;
                    raft_board(rid);
                    if (engine::build::Raft* rr = g_rafts.find(rid))
                        rr->ladder = (std::max)(-1, (std::min)(4, lad));
                }
                // One step at the still's weather, so the raft knows its
                // wind (the gauge reads it) -- a still never steps one.
                // Three seconds of it, then put back where it was: the
                // yard is braced and the sail filled as they would be.
                sync_sea(0.0f);
                for (int k = 0; k < 180; ++k) g_rafts.step(1.0f / 60.0f);
                if (engine::build::Raft* rr = g_rafts.find(rid)) {
                    rr->pos[0] = wpos[0]; rr->pos[2] = wpos[2];
                    rr->yaw = pyaw * 0.01745329f;
                    rr->yaw_rate = 0.0f;
                }
                raft_frame(0.0f);
                // --ui ran before this: let the panel see the raft.
                if (g_ui.ready()) for (int k = 0; k < 2; ++k) g_ui.update(0.25f);
                continue;
            }
            const float gen = g_world.ground().height(px, pz);
            const float pos[3] = {px, got >= 5 ? py : g_world.ground_below(px, pz, gen + 2.0f, true), pz};
            const float h = pyaw * 3.14159265f / 360.0f;
            const float q[4] = {0.0f, std::sin(h), 0.0f, std::cos(h)};
            g_structures.place(pt, pos, q, 0.0, true);
            put = true;
        }
        // --spit-meat <n> <seconds>: every spit put down holds n of its
        // first food, cooked that many seconds of play -- what a still
        // of a cooking station needs (ADR-017 decision 6).
        {
            const size_t sm = cm.find("--spit-meat ");
            int n = 0;
            float t = 0.0f;
            if (put && sm != std::string::npos && std::sscanf(cm.c_str() + sm + 12, "%d %f", &n, &t) >= 1) {
                // Put on one at a time, t / n apart: the first has cooked
                // t and the last t / n, so one still shows the range.
                g_structures.tick_fuel(0.0);
                for (int k = 0; k < n; ++k) {
                    for (const engine::build::Placed& q : g_structures.pieces()) {
                        const engine::build::PieceDef& d = g_pieces[int(q.type)];
                        if (d.cooks()) g_structures.cook_put(q.id, d.cook[0].raw);
                    }
                    g_structures.tick_cooking(t / float(n > 0 ? n : 1));
                }
            }
        }
        if (put) {
            g_renderer.set_structures(&g_structures);
            build_world_changed();
            build_lights_frame();
        }
    }
    // THE EMITTER CYCLE. The "before" is this world with nothing
    // emitting in it; then a lamp goes in and the cache is settled
    // with it; then it comes out and the MAIN capture below is the
    // "after". Before and after must match: a removal's invalidation
    // is the only thing that can take a lamp's light off a wall.
    uint32_t cycle_lamp = 0;
    if (g_emitter_cycle) {
        std::string e8;
        // THE "BEFORE" HAS TO BE A CLEAN ANSWER TOO. A build loaded
        // piece by piece has had its pieces dirtied many times over,
        // and before pass 0 learned to start from dark that left the
        // cache converged FURTHER than kBouncePasses -- so "before"
        // and "after" differed by how often the room had been
        // disturbed rather than by the lamp. Retracing everything
        // first makes both ends of the comparison the same function
        // of the same geometry, which is the whole claim.
        g_renderer.set_build_trace(false);
        g_renderer.set_build_trace(true);
        g_renderer.capture(v, (shot_path + ".before.bmp").c_str(), e8);
        const int t_cyc = g_pieces.find("mushroom_lamp");
        if (t_cyc >= 0) {
            float cf[3], cr[3], cu[3];
            g_camera.basis(cf, cr, cu);
            const float lp[3] = {
                g_emitter_at_set ? g_emitter_at[0] : g_camera.x + cf[0] * 2.0f,
                g_emitter_at_set ? g_emitter_at[1] : g_camera.y + cf[1] * 2.0f,
                g_emitter_at_set ? g_emitter_at[2] : g_camera.z + cf[2] * 2.0f};
            const float q0c[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            cycle_lamp = g_structures.place(t_cyc, lp, q0c, 0.0);
            g_renderer.set_structures(&g_structures);
            build_world_changed();
        }
        g_renderer.capture(v, (shot_path + ".lamp.bmp").c_str(), e8);
        if (cycle_lamp) {
            g_structures.remove(cycle_lamp);
            build_world_changed();
        }
    }
    // A SNAPSHOT TAKEN WALKING HAS A BODY IN IT, and a still of it had
    // none: the window places the character 90 frames in, which a
    // still never reaches. Stood where the snapshot's feet were, facing
    // the way the camera looks, so how a body is lit in a room can be
    // judged from the same view the player reported it in.
    if (g_snap_walk_frames >= 0 && g_anim.ready()) {
        g_walk = true;
        for (int k = 0; k < 3; ++k) g_feet[k] = g_snap_feet[k];
        g_cam_dist = g_snap_cam_dist;
        g_char_yaw = g_camera.yaw;
        g_have_prev_feet = false;
        for (int i = 0; i < 20; ++i) update_character(1.0f / 60.0f, 0.0f, 0.0f, 0.0f);
        publish_character();
    }
    copy_settle();             // --draw-mirror: the same still, of what a player is told
    bool ok = g_renderer.capture(v, shot_path.c_str(), error);
    if (g_emitter_cycle) {
        std::vector<unsigned char> pa, pb;
        auto slurp2 = [](const std::string& path, std::vector<unsigned char>& out) {
            FILE* f9 = std::fopen(path.c_str(), "rb");
            if (!f9) return false;
            std::fseek(f9, 0, SEEK_END);
            const long n9 = std::ftell(f9);
            std::fseek(f9, 54, SEEK_SET);
            if (n9 <= 54) { std::fclose(f9); return false; }
            out.resize(size_t(n9 - 54));
            const size_t g9 = std::fread(out.data(), 1, out.size(), f9);
            std::fclose(f9);
            return g9 == out.size();
        };
        // COUNTED ONLY WHERE THE LAMP'S LIGHT LANDED, which is the
        // `--particle-burst` lesson over again: two captures of the
        // same world differ anyway (TAA, the ambient field, the sun
        // through a gap), and the first version of this counted 1420
        // pixels with the lamp's light told and 1422 with it NOT --
        // a measurement that would have passed with the whole cache
        // deleted. The mask is where the LIT capture differs from the
        // before, so what is counted is the lamp's own footprint; the
        // rest of the frame is reported beside it as the drift floor.
        std::vector<unsigned char> pl;
        int moved2 = 0, worst = 0, drift = 0;
        size_t mask_px = 0;
        const bool got9 = slurp2(shot_path + ".before.bmp", pa) &&
                          slurp2(shot_path, pb) && slurp2(shot_path + ".lamp.bmp", pl) &&
                          pa.size() == pb.size() && pa.size() == pl.size();
        if (got9)
            for (size_t i = 0; i + 2 < pa.size(); i += 3) {
                auto dif = [&](const std::vector<unsigned char>& x) {
                    return (std::max)((std::max)(std::abs(int(pa[i]) - int(x[i])),
                                                 std::abs(int(pa[i+1]) - int(x[i+1]))),
                                      std::abs(int(pa[i+2]) - int(x[i+2])));
                };
                const int dd = dif(pb);
                if (dif(pl) > 8) {
                    ++mask_px;
                    if (dd > worst) worst = dd;
                    if (dd > 4) ++moved2;
                } else if (dd > 4) {
                    ++drift;
                }
            }
        const size_t px9 = got9 ? pa.size() / 3 : 0;
        // A capture settles the cache, so the two frames differ only
        // in what the lamp left behind. The bound is a handful of
        // pixels of TAA drift, not a share of the frame: a wall still
        // carrying a lamp is thousands.
        // A wall still carrying a lamp is a large share of the mask;
        // a per cent of it is the two captures' own noise.
        const bool okc = got9 && mask_px > 0 && moved2 * 50 <= int(mask_px);
        if (FILE* cf2 = std::fopen((shot_path + ".emitter.txt").c_str(), "w")) {
            std::fprintf(cf2, "--emitter-cycle: a lamp placed into the loaded build, the\n"
                              "cache settled, the lamp taken away, the cache settled again.\n\n"
                              "pieces %zu, lamp %s\n"
                              "the lamp lit %zu of %zu pixels; of those, %d are still lit\n"
                              "after it was taken away (worst %d levels), against %d elsewhere\n"
                              "-- the two captures' own drift\n\n"
                              "%s\n",
                         g_structures.pieces().size(), cycle_lamp ? "placed" : "NOT PLACED",
                         mask_px, px9, moved2, worst, drift,
                         okc ? "ok   the room is back where it started"
                             : "FAIL the lamp's light outlived the lamp");
            std::fclose(cf2);
        }
        g_particle_fail += okc ? 0 : 1;
    }
    // --translucent-test's guard (docs/adr-013 phase 1). FOUR captures,
    // compared in ADJACENT PAIRS, which is --particle-burst's hardest
    // lesson carried in rather than relearned: successive captures of
    // one scene drift, and the drift GROWS with how far apart two
    // captures are, so a pair two apart is measured against a floor
    // bigger than its own signal.
    //
    //   A  everything on        A vs B: the pass's OWN HAZE
    //   B  its haze off         B vs C: that it DREW
    //   C  the layer off        C vs D: the DRIFT FLOOR, measured
    //   D  the layer off again
    //
    // D exists because every threshold below is a ratio against it. A
    // guard that picks its floor by eye is a guard that passes with the
    // draw deleted, which is what happened the first time this engine
    // measured a blended pass.
    if (g_trans_test) {
        const std::string tp = shot_path + ".translucent.txt";
        FILE* tf = std::fopen(tp.c_str(), "w");
        int bad = 0;
        auto say = [&](bool good, const char* what) {
            if (!good) ++bad;
            if (tf) std::fprintf(tf, "  %-4s %s\n", good ? "ok" : "FAIL", what);
        };
        auto slurp = [](const std::string& path, std::vector<unsigned char>& out) {
            FILE* f3 = std::fopen(path.c_str(), "rb");
            if (!f3) return false;
            std::fseek(f3, 0, SEEK_END);
            const long n = std::ftell(f3);
            std::fseek(f3, 54, SEEK_SET);
            if (n <= 54) { std::fclose(f3); return false; }
            out.resize(size_t(n - 54));
            const size_t g2 = std::fread(out.data(), 1, out.size(), f3);
            std::fclose(f3);
            return g2 == out.size();
        };
        // A world point to a BMP pixel. The rows of a BMP run BOTTOM
        // UP, so screen +y is +row here and nothing is flipped.
        auto project = [&](const float p[3], int& px, int& py) {
            float d[3];
            for (int k = 0; k < 3; ++k) d[k] = p[k] - v.cam_pos[k];
            const float z = d[0] * v.cam_fwd[0] + d[1] * v.cam_fwd[1] + d[2] * v.cam_fwd[2];
            if (z <= 0.1f) return false;
            const float x = d[0] * v.cam_right[0] + d[1] * v.cam_right[1] + d[2] * v.cam_right[2];
            const float y = d[0] * v.cam_up[0] + d[1] * v.cam_up[1] + d[2] * v.cam_up[2];
            px = int((((x / z) / (v.tan_half_fov * v.aspect)) * 0.5f + 0.5f) * float(g_res_w));
            py = int((((y / z) / v.tan_half_fov) * 0.5f + 0.5f) * float(g_res_h));
            return px >= 0 && px < int(g_res_w) && py >= 0 && py < int(g_res_h);
        };
        // The pixels an element of `size` metres covers at `dist`, with
        // room for the burst's own scatter and its drift.
        // The pixels an element of `world` metres covers at `dist`,
        // with room for the burst's own scatter. `world` is the SCALED
        // size, not the row's: the far burst is emitted 12x bigger, and
        // measuring it in a box sized for the row read three pixels.
        auto radius_px = [&](float dist, float world) {
            const float r = (world + 2.0f * 0.15f) / (dist > 0.1f ? dist : 0.1f);
            const float px = (r / (2.0f * v.tan_half_fov)) * float(g_res_h);
            return px < 3.0f ? 3.0f : px;
        };

        // FROZEN from here: each capture would otherwise fly the burst
        // another 0.27 s, and B would hold the same elements somewhere
        // else rather than the same elements without their haze.
        g_renderer.set_post_dt_override(0.0f);
        const std::string pb = shot_path + ".nohaze.bmp";
        const std::string pc = shot_path + ".off.bmp";
        const std::string pd = shot_path + ".off2.bmp";
        std::string e1, e2, e3;
        g_renderer.set_translucent_haze(false);
        const bool okb = g_renderer.capture(v, pb.c_str(), e1);
        g_renderer.set_particles_translucent(false);
        const bool okc = g_renderer.capture(v, pc.c_str(), e2);
        const bool okd = g_renderer.capture(v, pd.c_str(), e3);
        g_renderer.set_particles_translucent(true);
        g_renderer.set_translucent_haze(true);
        // PHASE 2's own adjacent pair: the same scene with the sort on
        // and with the list left in pool order. Nothing else differs,
        // so every pixel between them is the order things were drawn
        // in -- and the pair is adjacent, so its drift floor is the
        // small one.
        const std::string pe_path = shot_path + ".sorted.bmp";
        const std::string pf_path = shot_path + ".unsorted.bmp";
        std::string e4, e5;
        // AND THE LIST IS READ AFTER EACH, not once at the end. The
        // first version read it after the LAST capture -- which is the
        // deliberately unsorted one -- and reported the sorted list as
        // scrambled, 17 pairs out of order. The readback holds whatever
        // the most recent frame wrote, and capture() waits for the GPU,
        // so the place to read it is here.
        //
        // It also puts the MUTATION INSIDE THE RUN: the same list with
        // the sort off must be out of order, or the subject is already
        // sorted by luck and the check below proves nothing.
        const bool oke = g_renderer.capture(v, pe_path.c_str(), e4);
        std::vector<engine::Particles::SortEntry> sorted_list;
        unsigned sorted_count = 0;
        const bool got_sorted = g_renderer.read_translucent_list(sorted_list, sorted_count);
        g_renderer.set_translucent_sort(false);
        const bool okf = g_renderer.capture(v, pf_path.c_str(), e5);
        std::vector<engine::Particles::SortEntry> pool_list;
        unsigned pool_count = 0;
        const bool got_pool = g_renderer.read_translucent_list(pool_list, pool_count);
        g_renderer.set_translucent_sort(true);
        // AND ONE MORE ADJACENT PAIR for phase 3: the same scene with
        // six-way lighting and with phase 1's flat stand-in. The
        // checks on the baked DATA above cannot see this -- the bake
        // exists whether or not the shader reads it, so --no-sixway
        // leaves them all green. This is the only thing that says the
        // pass actually uses what was baked.
        const std::string pg_path = shot_path + ".sixway.bmp";
        const std::string ph_path = shot_path + ".flat.bmp";
        std::string e6, e7;
        const bool okg = g_renderer.capture(v, pg_path.c_str(), e6);
        g_renderer.set_sixway(false);
        const bool okh = g_renderer.capture(v, ph_path.c_str(), e7);
        g_renderer.set_sixway(true);
        auto out_of_order = [](const std::vector<engine::Particles::SortEntry>& l, float& worst) {
            int n = 0;
            worst = 0.0f;
            for (size_t q = 1; q < l.size(); ++q)
                if (l[q].key > l[q - 1].key) {
                    ++n;
                    const float d = l[q].key - l[q - 1].key;
                    if (d > worst) worst = d;
                }
            return n;
        };

        std::vector<unsigned char> A, B, C, D;
        const bool got_all = slurp(shot_path, A) && slurp(pb, B) && slurp(pc, C) &&
                             slurp(pd, D) && A.size() == B.size() && B.size() == C.size() &&
                             C.size() == D.size() && A.size() >= 3;
        if (tf) {
            std::fprintf(tf,
                         "--translucent-test: the TRANSLUCENT pass (docs/adr-013 phase 1),\n"
                         "drawn after the composite where the sea draws.\n\n");
            std::fprintf(tf, "emitted: %d near at %.1f m, %d far at %.1f m, %d on the ground, %d behind it\n",
                         g_trans_emit_near, g_trans_near_d, g_trans_emit_far, g_trans_far_d,
                         g_trans_emit_ground, g_trans_emit_buried);
            if (!g_trans_ground_ok)
                std::fprintf(tf, "no ground within 400 m ahead: the depth checks stand down\n");
            std::fprintf(tf, "captures: %s %s %s\n\n", okb ? "nohaze" : "NOHAZE FAILED",
                         okc ? "off" : "OFF FAILED", okd ? "off2" : "OFF2 FAILED");
        }
        say(g_trans_emit_near > 0 && g_trans_emit_far > 0, "the bursts were emitted");
        say(got_all, "all four captures read back");

        // The per-pixel change between two captures, over a box.
        auto box_change = [&](const std::vector<unsigned char>& X,
                              const std::vector<unsigned char>& Y, int cx, int cy, int r,
                              int& over, double& mean, int cut = 8) {
            over = 0; mean = 0.0; int n = 0;
            for (int yy = cy - r; yy <= cy + r; ++yy) {
                if (yy < 0 || yy >= int(g_res_h)) continue;
                for (int xx = cx - r; xx <= cx + r; ++xx) {
                    if (xx < 0 || xx >= int(g_res_w)) continue;
                    const size_t i = (size_t(yy) * g_res_w + size_t(xx)) * 3;
                    if (i + 2 >= X.size()) continue;
                    int m = 0;
                    for (int c = 0; c < 3; ++c) {
                        const int e = int(X[i + c]) - int(Y[i + c]);
                        const int ae = e < 0 ? -e : e;
                        if (ae > m) m = ae;
                    }
                    if (m > cut) ++over;
                    mean += double(m);
                    ++n;
                }
            }
            if (n) mean /= double(n);
        };

        if (got_all) {
            // --- 1. THE PASS DREW, against a MEASURED drift floor ----
            // AT THREE THRESHOLDS, because at 8 levels everything
            // drifts: two captures with the layer off in BOTH differ
            // on 68,383 pixels there, 13% of the frame, which is more
            // than the elements are worth. --particle-burst measures
            // its own floor at 96 levels for exactly this reason. The
            // assertion is on 32 and above, where drift is small and
            // a translucent element is still worth tens of levels.
            int drew[3] = {0, 0, 0}, drift[3] = {0, 0, 0};
            {
                const int cut[3] = {8, 32, 96};
                for (size_t i = 0; i + 2 < B.size(); i += 3) {
                    int m1 = 0, m2 = 0;
                    for (int c = 0; c < 3; ++c) {
                        int e = int(B[i + c]) - int(C[i + c]); if (e < 0) e = -e;
                        if (e > m1) m1 = e;
                        int f4 = int(C[i + c]) - int(D[i + c]); if (f4 < 0) f4 = -f4;
                        if (f4 > m2) m2 = f4;
                    }
                    for (int t = 0; t < 3; ++t) {
                        if (m1 > cut[t]) ++drew[t];
                        if (m2 > cut[t]) ++drift[t];
                    }
                }
            }
            if (tf) {
                std::fprintf(tf, "\ndrew, against the same shot with the layer off:\n");
                std::fprintf(tf, "  %7d pixels over 8 levels   (drift floor %7d)\n", drew[0], drift[0]);
                std::fprintf(tf, "  %7d over 32               (drift floor %7d)\n", drew[1], drift[1]);
                std::fprintf(tf, "  %7d over 96               (drift floor %7d)\n", drew[2], drift[2]);
            }
            // ...and the ASSERTION is local, in the near element's own
            // box against the SAME BOX's drift. Over the whole frame
            // the drift is the trees' and the grass's fade dither,
            // which walks per frame by design and is spread
            // everywhere; inside one element's box there is almost
            // none, so the margin there is the honest one. The
            // whole-frame figures above stay as the thing to read when
            // this goes red.
            {
                int bx2 = 0, by2 = 0;
                int drew_box = 0, drift_box = 0;
                double junk = 0.0;
                if (project(g_trans_near, bx2, by2)) {
                    // AT 24 LEVELS, not 8. The drift is the trees' and
                    // the grass's fade dither, which is everywhere and
                    // small; an element worth seeing moves a pixel by
                    // tens. At 8 the box reads 6666 against 2741 of
                    // drift and the margin is 2.4x, which is a number
                    // a deleted draw could get close to.
                    const int r2 = int(radius_px(g_trans_near_d, 1.4f));
                    box_change(B, C, bx2, by2, r2, drew_box, junk, 24);
                    box_change(C, D, bx2, by2, r2, drift_box, junk, 24);
                }
                if (tf)
                    std::fprintf(tf, "  in the near element's own box: %d changed, drift %d\n",
                                 drew_box, drift_box);
                say(drew_box > 200 && drew_box > 4 * (drift_box + 1),
                    "the pass drew, well over the drift in the same box");
            }

            // --- 2. SOFT, NOT A CUT-OUT ------------------------------
            // The one property that separates this pass from the two
            // in the scene. An alpha-TESTED card spends WHOLE pixels,
            // so its edge is one or two pixels wide at any size; soft
            // alpha's falls away over tens. Measured ON A SCANLINE
            // through the near element, which keeps it LOCAL -- the
            // drift above is spread over the whole frame and there is
            // almost none inside one element's box.
            int ramp = 0, peak = 0, nx0 = 0, ny0 = 0;
            if (project(g_trans_near, nx0, ny0)) {
                const int r = int(radius_px(g_trans_near_d, 1.4f));
                std::vector<int> line;
                for (int xx = nx0 - r; xx <= nx0 + r; ++xx) {
                    if (xx < 0 || xx >= int(g_res_w)) continue;
                    const size_t i = (size_t(ny0) * g_res_w + size_t(xx)) * 3;
                    if (i + 2 >= B.size()) continue;
                    int m = 0;
                    for (int c = 0; c < 3; ++c) {
                        int e = int(B[i + c]) - int(C[i + c]); if (e < 0) e = -e;
                        if (e > m) m = e;
                    }
                    line.push_back(m);
                    if (m > peak) peak = m;
                }
                for (size_t q = 0; q < line.size(); ++q)
                    if (line[q] > peak / 5 && line[q] < (peak * 4) / 5) ++ramp;
                if (tf)
                    std::fprintf(tf, "soft: a scanline through the near element peaks at %d levels "
                                     "and spends %d of %d pixels part way\n",
                                 peak, ramp, int(line.size()));
            }
            // THE THRESHOLD IS SET FROM THE MUTANT, not from taste,
            // and the first one was wrong: at `ramp >= 8` this check
            // PASSED WITH THE PASS SWITCHED OFF (--no-translucent),
            // where the scanline is pure drift and still spends 11 of
            // its 231 pixels part way. Drawn it spends 70. 30 sits
            // between the two with room on both sides.
            //
            // The PEAK is deliberately not part of the test: drift
            // alone peaks at 71 levels somewhere on the line, so it
            // separates nothing. The number of pixels part way is what
            // a hard edge cannot have.
            say(ramp >= 30,
                "it is SOFT: the element's edge falls away over many pixels");

            // --- 3. THE DEPTH TEST -----------------------------------
            if (g_trans_ground_ok) {
                int bx = 0, by = 0;
                const bool on_screen = project(g_trans_buried, bx, by);
                int o8 = 0, odrift = 0, brad = 0; double mn = 0.0, junk2 = 0.0;
                if (on_screen) {
                    float dd[3];
                    for (int k = 0; k < 3; ++k) dd[k] = g_trans_buried[k] - v.cam_pos[k];
                    const float dist = std::sqrt(dd[0] * dd[0] + dd[1] * dd[1] + dd[2] * dd[2]);
                    brad = int(radius_px(dist, 1.4f * g_trans_buried_scale));
                    box_change(B, C, bx, by, brad, o8, mn);
                    // AGAINST THE DRIFT IN THE SAME BOX, which every
                    // other count in this mode is measured against and
                    // this one was not: it had a bare `< 40`. Two
                    // captures of one scene differ anyway (TAA, the
                    // meter), and in this box they differ by about a
                    // hundred -- so the constant sat BELOW the floor
                    // and the check was reporting the weather. That is
                    // what made it read as a regression when elements
                    // began to grow: the box moved, the floor moved
                    // with it, and the threshold did not.
                    box_change(C, D, bx, by, brad, odrift, junk2);
                }
                // WHERE THE BOX IS, printed. Three goes at this check
                // were spent reasoning about projected positions that
                // nothing printed; the subject it kept colliding with
                // is 232 pixels across and the collision is one
                // subtraction to see.
                if (tf)
                    std::fprintf(tf, "buried (%.0f m under the ground, %s) at (%d, %d) r %d: "
                                     "%d pixels changed in its box, drift %d%s\n",
                                 g_trans_buried_m,
                                 on_screen ? "in frame" : "OUT of frame", bx, by, brad,
                                 o8, odrift, g_trans_buried_up ? "   [MUTANT: it is ABOVE the ground]" : "");
                // TWICE THE DRIFT, and BOTH ENDS ARE MEASURED. The
                // buried box reads 76 against a floor of 77 -- it IS
                // the floor -- and the MUTANT, the same subject a
                // quarter of the way along the SAME ray so it lands on
                // the same pixel in open air, reads 10,787 against 739.
                // 14.6x against 1.0x is a separation with nothing to
                // argue about.
                //
                // The mutant used to be placed the same distance ABOVE
                // the ground, which moved its box across the frame to
                // somewhere brighter with its own floor: 131 against
                // 131, passing with the depth test mutated. A mutant
                // that moves what it measures is not a mutant.
                //
                // 18 m put the box in the CANOPY, where the floor is a
                // fifth of the box: the two ends came out at 2.15 and
                // 2.58, which is no separation at all, and a bare
                // `o8 < 40` there was simply below the floor -- the
                // check had been reporting the weather, and read as a
                // regression the day the elements grew and the box
                // moved. Scaling the subject up does not help either
                // (1.93 against 2.58 at 4x): a bigger box takes in
                // proportionally more drift.
                say(!on_screen || o8 <= 2 * (odrift + 1),
                    "an element behind the ground is not drawn (the depth test)");
            }

            // --- 4. ITS OWN HAZE, AT ITS OWN DISTANCE ----------------
            // A vs B is the same elements with and without the air in
            // front of them. The FAR one must move a great deal more
            // than the near one: that ratio is the whole of what
            // drawing after the composite buys, and the only number
            // here that could not be had any other way.
            int nx = 0, ny = 0, fx = 0, fy = 0;
            const bool pn = project(g_trans_near, nx, ny);
            const bool pf = project(g_trans_far, fx, fy);
            // AS A SHARE OF THE ELEMENT'S OWN CONTRIBUTION, not in
            // absolute levels, and that is the whole difficulty of
            // measuring this. Haze pulls a thing towards the sky's
            // colour, and a pale grey element is ALREADY near that
            // colour, so switching the haze off moves it by a level or
            // two however far away it is -- the first version read
            // -0.62 near and -1.14 far, both under the drift, which is
            // no measurement at all. What is scale-free is how much of
            // the element's OWN contribution the air in front changes:
            // |A-B| over |B-C|, in the same box, each with that box's
            // drift taken off. A far element is faint and still has a
            // large share; a near one is strong and has almost none.
            int j0 = 0, j1 = 0, j2 = 0, j3 = 0;
            double nhz = 0.0, nself = 0.0, ndrift = 0.0;
            double fhz = 0.0, fself = 0.0, fdrift = 0.0;
            const int rn = int(radius_px(g_trans_near_d, 1.4f)), rf = int(radius_px(g_trans_far_d, g_trans_far_size));
            if (pn) {
                box_change(A, B, nx, ny, rn, j0, nhz);
                box_change(B, C, nx, ny, rn, j1, nself);
                box_change(C, D, nx, ny, rn, j2, ndrift);
            }
            if (pf) {
                box_change(A, B, fx, fy, rf, j3, fhz);
                box_change(B, C, fx, fy, rf, j3, fself);
                box_change(C, D, fx, fy, rf, j3, fdrift);
            }
            const double nnum = nhz - ndrift, nden = nself - ndrift;
            const double fnum = fhz - fdrift, fden = fself - fdrift;
            const double nshare = nden > 0.05 ? nnum / nden : 0.0;
            const double fshare = fden > 0.05 ? fnum / fden : 0.0;
            if (tf)
                std::fprintf(tf, "  near at (%d, %d) r %d raw %.2f/%.2f/%.2f; "
                                 "far at (%d, %d) r %d raw %.2f/%.2f/%.2f\n",
                             nx, ny, rn, nhz, nself, ndrift, fx, fy, rf, fhz, fself, fdrift);
            if (tf)
                std::fprintf(tf,
                             "haze: near (%.1f m, %s) the air changes %.2f of %.2f levels "
                             "the element is worth = %.1f%%; far (%.1f m, %s) %.2f of %.2f = %.1f%%\n",
                             g_trans_near_d, pn ? "in frame" : "OUT", nnum, nden, 100.0 * nshare,
                             g_trans_far_d, pf ? "in frame" : "OUT", fnum, fden, 100.0 * fshare);
            // REPORTED, NOT ASSERTED, and that is the honest outcome
            // rather than a concession. Three ways of measuring this
            // were built and all three failed for the SAME structural
            // reason: a translucent element is worth half a level to
            // five levels of its own box's mean, and the air in front
            // of it changes a FRACTION of that -- which is under the
            // drift between two captures of one scene. Switching the
            // pass's haze off moved the near box by -1.32 levels and
            // the far box by -0.81, both below their own drift, at
            // 36 m, 151 m and 242 m alike, at 1x, 3x and 8x fog.
            //
            // The haze is not absent; it is small and the instrument
            // is coarse. What it would take is a subject whose colour
            // is FAR from the sky's -- the air pulls everything
            // towards that and a pale grey element starts there --
            // standing against dark terrain several hundred metres
            // off, which this vantage has nowhere to put: looking down
            // from 22 m the furthest terrain-backed sight line in the
            // frame is 36 m and everything past it is skyline.
            //
            // Tuning the threshold until this went green would have
            // been a guard that passes with the haze deleted. This
            // layer has shipped one of those already.
            if (tf)
                std::fprintf(tf,
                             "  (reported, NOT asserted: the signal is under the drift at "
                             "every distance this vantage can reach -- main.cpp says what it "
                             "would take)\n");

            // --- 5. SORTED, BACK TO FRONT (phase 2) ------------------
            // Two overlapping elements on one ray, emitted NEAR FIRST
            // so the pool's own order is wrong, the near one DARK and
            // the far one pale. Drawn correctly the dark element is on
            // top and the overlap is DARKER; in pool order the pale
            // one is painted last and it comes out paler.
            //
            // A SIGNED assertion, not "the pixels differ": which way
            // it goes is the whole claim, and a bare difference would
            // pass with the sort replaced by any other permutation.
            //
            // TWO ELEMENTS OF THE SAME COLOUR WOULD NOT DO, and that
            // is arithmetic rather than taste: a*c + (1-a)(b*c +
            // (1-b)B) and b*c + (1-b)(a*c + (1-a)B) are the same
            // expression. A same-colour test passes with the sort
            // deleted, which is the whole reason vapour_dark exists.
            {
                std::vector<unsigned char> E, F;
                int px2 = 0, py2 = 0;
                const bool pp = project(g_trans_pair_near, px2, py2);
                if (oke && okf && slurp(pe_path, E) && slurp(pf_path, F) &&
                    E.size() == F.size() && pp) {
                    const int r3 = int(radius_px(kTransPairNear, 1.4f));
                    auto luma = [&](const std::vector<unsigned char>& X) {
                        double sum = 0.0;
                        int n = 0;
                        for (int yy = py2 - r3; yy <= py2 + r3; ++yy) {
                            if (yy < 0 || yy >= int(g_res_h)) continue;
                            for (int xx = px2 - r3; xx <= px2 + r3; ++xx) {
                                if (xx < 0 || xx >= int(g_res_w)) continue;
                                const size_t i = (size_t(yy) * g_res_w + size_t(xx)) * 3;
                                if (i + 2 >= X.size()) continue;
                                // BGR, as a BMP stores it.
                                sum += 0.114 * X[i] + 0.587 * X[i + 1] + 0.299 * X[i + 2];
                                ++n;
                            }
                        }
                        return n ? sum / double(n) : 0.0;
                    };
                    const double ls = luma(E), lu = luma(F);
                    // A BOX MEAN IS TOO BLUNT HERE and the first
                    // version used one: the box is most of a frame of
                    // terrain and grass, the two elements cover a
                    // fraction of it, and the overlap came out 0.36
                    // levels darker against 5.35 of drift -- the right
                    // SIGN and no margin at all.
                    //
                    // Counting pixels SIGNED fixes that without
                    // shrinking the subject: where the sort matters a
                    // pixel moves one way, and drift moves pixels both
                    // ways about equally. So the claim is "far more
                    // pixels got darker than got lighter", which is
                    // the same statement about direction and does not
                    // care how much background is in the box.
                    int darker = 0, lighter = 0;
                    for (int yy = py2 - r3; yy <= py2 + r3; ++yy) {
                        if (yy < 0 || yy >= int(g_res_h)) continue;
                        for (int xx = px2 - r3; xx <= px2 + r3; ++xx) {
                            if (xx < 0 || xx >= int(g_res_w)) continue;
                            const size_t i = (size_t(yy) * g_res_w + size_t(xx)) * 3;
                            if (i + 2 >= E.size()) continue;
                            const double a = 0.114 * E[i] + 0.587 * E[i + 1] + 0.299 * E[i + 2];
                            const double b = 0.114 * F[i] + 0.587 * F[i + 1] + 0.299 * F[i + 2];
                            if (b - a > 6.0) ++darker;
                            if (a - b > 6.0) ++lighter;
                        }
                    }
                    int fx2 = 0, fy2 = 0;
                    project(g_trans_pair_far, fx2, fy2);
                    // THE LIST ITSELF, not a photograph of it. The
                    // pixel numbers above are kept as a reading and
                    // asserted on NOTHING, because they cannot see
                    // this: two adjacent captures of one scene differ
                    // on 193,190 pixels by more than two levels on
                    // their own, and two overlapping elements swapping
                    // order is worth far less than that. Three
                    // versions of a pixel test were built -- a box
                    // mean, a signed pixel count, both ways round --
                    // and all three measured drift.
                    //
                    // What the sort CLAIMS is exact and is in the
                    // list: non-increasing view depth, farthest first.
                    // So that is what is checked, and the mutant
                    // (--no-translucent-sort) leaves the gather's own
                    // order, which follows the pool.
                    if (tf)
                        std::fprintf(tf,
                                     "sort: pair at (%d, %d) r %d and (%d, %d); the overlap "
                                     "reads %.2f sorted against %.2f in pool order "
                                     "(reported, not asserted -- drift is larger)\n"
                                     "     %d pixels got darker, %d lighter\n",
                                     px2, py2, r3, fx2, fy2, ls, lu, darker, lighter);
                    float ws = 0.0f, wp = 0.0f;
                    const int bad_sorted = out_of_order(sorted_list, ws);
                    const int bad_pool = out_of_order(pool_list, wp);
                    if (tf)
                        std::fprintf(tf,
                                     "sort: %u of %u gathered. SORTED: %d pairs out of order"
                                     " (worst %.2f m). POOL ORDER: %d out of order (worst"
                                     " %.2f m)\n",
                                     unsigned(sorted_list.size()), sorted_count, bad_sorted,
                                     ws, bad_pool, wp);
                    say(got_sorted && sorted_list.size() >= 8,
                        "the sorted list came back with the elements in it");
                    say(got_sorted && !sorted_list.empty() && bad_sorted == 0,
                        "SORTED back to front: every entry is at least as far as the next");
                    // The mutation, in the same run: unsorted MUST be
                    // out of order, or the subject was already sorted by
                    // luck and the line above proves nothing.
                    say(got_pool && bad_pool > 0,
                        "...and the same elements in pool order are NOT, so that is a test");
                    say(sorted_count <= unsigned(kTransSortNCheck),
                        "nothing was dropped: the gather stayed inside the sort's cap");
                    // --- 6. THE SIX-WAY BAKE (phase 3) --------------
                    // ON THE BAKED DATA, not on pixels, for the reason
                    // the sort had to learn: what six-way claims is
                    // arithmetic over seven numbers a texel, and a
                    // tonemapped frame cannot hold that against drift.
                    const engine::SixWay& sw = g_renderer.sixway();
                    const std::vector<engine::SixWay::Texel>& tx = sw.texels();
                    int covered = 0;
                    // THE MEAN COVERAGE, which is how SOLID a puff is and
                    // is the number the count cannot give: eroding the bake
                    // takes optical depth out of every texel it does not
                    // delete, so the covered count can barely move while the
                    // element goes half as thick. Tuning the shape against
                    // the count alone sent the plume faint twice.
                    double cov_sum = 0.0;
                    double spread = 0.0, worst_sum = 0.0, worst_axis = 0.0;
                    engine::SixWay::Texel ones;
                    for (int k = 0; k < 6; ++k) ones.dir[k] = 1.0f;
                    ones.coverage = 1.0f;
                    // ENERGY: the weights are |l| per axis over their
                    // sum, so a texel whose six are all 1 must blend to
                    // 1 from ANY direction. Through the shipping blend.
                    for (int d = 0; d < 97; ++d) {
                        const float ang = float(d) * 0.8975f;
                        float l[3] = {std::cos(ang), std::sin(ang * 1.7f),
                                      std::sin(ang) * 0.6f};
                        const double e =
                            std::fabs(double(engine::SixWay::blend(ones, l)) - 1.0);
                        if (e > worst_sum) worst_sum = e;
                    }
                    for (size_t q = 0; q < tx.size(); ++q) cov_sum += double(tx[q].coverage);
                    for (size_t q = 0; q < tx.size(); ++q) {
                        if (tx[q].coverage < 0.15f) continue;
                        ++covered;
                        float lo = tx[q].dir[0], hi = tx[q].dir[0];
                        for (int k = 1; k < 6; ++k) {
                            if (tx[q].dir[k] < lo) lo = tx[q].dir[k];
                            if (tx[q].dir[k] > hi) hi = tx[q].dir[k];
                        }
                        spread += double(hi) - double(lo);
                        // ...and exactly AT an axis the blend must
                        // return that axis own channel, with no leak.
                        for (int k = 0; k < 6; ++k) {
                            float l[3] = {0, 0, 0};
                            l[k / 2] = (k & 1) ? -1.0f : 1.0f;
                            const double e =
                                std::fabs(double(engine::SixWay::blend(tx[q], l)) -
                                          double(tx[q].dir[k]));
                            if (e > worst_axis) worst_axis = e;
                        }
                    }
                    const double mean_spread = covered ? spread / double(covered) : 0.0;
                    const double mean_cov = tx.empty() ? 0.0 : cov_sum / double(tx.size());
                    if (tf)
                        std::fprintf(tf,
                                     "six-way: %d of %u texels covered, mean coverage %.3f "
                                     "over the whole card; the six differ by "
                                     "%.3f on average (0 would be a flat bake)\n"
                                     "six-way: energy worst %.6f off 1.0; at an axis worst "
                                     "%.6f off that axis own channel\n",
                                     covered, unsigned(tx.size()), mean_cov, mean_spread, worst_sum,
                                     worst_axis);
                    say(!tx.empty() && covered > 500,
                        "the bake has an element in it (most of the card is covered)");
                    say(worst_sum < 1e-5,
                        "ENERGY CONSERVING: the weights sum to one from every direction");
                    say(worst_axis < 1e-5,
                        "...and at an axis the blend is exactly that axis own bake");
                    // THE ONE THAT SAYS THE BAKE DID SOMETHING. A flat
                    // bake -- six identical channels -- passes both
                    // checks above perfectly and has no self-shadowing
                    // at all, which is precisely what phase 3 is for.
                    say(mean_spread > 0.10,
                        "SELF-SHADOWED: the lit side and the far side really differ");

                    // --- 7. THE SHADOW ONE ELEMENT CASTS ON ANOTHER --
                    // (phase 4). On the SHADOW VALUES, for the reason
                    // the sort and the bake both had to learn: this is
                    // arithmetic about one float an element, and a
                    // tonemapped frame cannot hold it against drift.
                    //
                    // The subject is already in shot: the sorting pair
                    // is a TIGHT burst, so its elements stack on top of
                    // each other and the ones behind must lose most of
                    // the light, while the isolated subjects keep
                    // nearly all of it. BOTH ENDS MATTER -- a pass that
                    // shadowed everything equally would sail through a
                    // check that only looked for darkening.
                    std::vector<float> shade;
                    const bool got_shade = g_renderer.read_translucent_shadow(shade);
                    float dark = 1.0f, bright = 0.0f;
                    int shaded = 0;
                    if (got_shade)
                        for (size_t q = 0; q < sorted_list.size() && q < shade.size(); ++q) {
                            if (shade[q] < dark) dark = shade[q];
                            if (shade[q] > bright) bright = shade[q];
                            if (shade[q] < 0.85f) ++shaded;
                        }
                    if (tf)
                        std::fprintf(tf,
                                     "group: the darkest element keeps %.3f of the key light, "
                                     "the brightest %.3f; %d of %u shaded below 0.85\n",
                                     dark, bright, shaded, unsigned(sorted_list.size()));
                    say(got_shade && !sorted_list.empty(), "the group shadows came back");
                    say(got_shade && dark < 0.70f,
                        "SHADOWED: an element behind others loses most of the key light");
                    say(got_shade && bright > 0.97f,
                        "...and one with nothing in front of it keeps nearly all of it");
                    // ...AND THE SHADER READS IT. Everything above is
                    // about the bake and stays green with --no-sixway,
                    // because the data is baked either way.
                    {
                        std::vector<unsigned char> G, H;
                        if (okg && okh && slurp(pg_path, G) && slurp(ph_path, H) &&
                            G.size() == H.size() && pn) {
                            int lit_px = 0, drift_px = 0;
                            double junk2 = 0.0;
                            box_change(G, H, nx, ny, rn, lit_px, junk2, 24);
                            box_change(C, D, nx, ny, rn, drift_px, junk2, 24);
                            if (tf)
                                std::fprintf(tf,
                                             "six-way: lit against flat, %d pixels changed in "
                                             "the near element's box (drift %d)\n",
                                             lit_px, drift_px);
                            say(lit_px > 400 && lit_px > 3 * (drift_px + 1),
                                "...and the DRAW reads the bake: lighting it six-way moves it");
                        }
                    }

                } else if (tf) {
                    std::fprintf(tf, "sort: the pair was not in frame; not measured\n");
                }
            }
        }
        if (tf) {
            std::fprintf(tf,
                         "\nNot covered here: the shadow one element casts on ANOTHER\n"
                         "(phase 4). Six-way gives each element its own insides; it\n"
                         "cannot tell one that the elements above it are shading it,\n"
                         "and in a plume that term is most of the form.\n");
            std::fprintf(tf, "\nfailures: %d\n", bad);
            std::fclose(tf);
        }
        if (bad) g_particle_fail = bad;
        std::printf("--translucent-test: %d failures, %s\n", bad, tp.c_str());
    }

    // --particle-burst's guard. Nothing else in the engine can see
    // whether a particle was drawn: every other check would stay green
    // with the draw deleted, which is exactly the silence this exists
    // to break.
    if (g_particle_burst) {
        int live = 0;
        float lo = 0.0f, hi = 0.0f, speed = 0.0f;
        const bool got = g_renderer.particle_stats(live, lo, hi, speed);
        const std::string pp = shot_path + ".particles.txt";
        FILE* pf2 = std::fopen(pp.c_str(), "w");
        int bad = 0;
        auto say = [&](bool good, const char* what) {
            if (!good) ++bad;
            if (pf2) std::fprintf(pf2, "  %-4s %s\n", good ? "ok" : "FAIL", what);
        };
        if (pf2) {
            std::fprintf(pf2, "--particle-burst: one burst of wood chips, flown by the\n"
                              "still's own sixteen warm-up frames at 1/20 s each.\n\n");
            std::fprintf(pf2, "emitted %d at (%.2f, %.2f, %.2f)\n",
                         g_particle_emitted, g_particle_at[0], g_particle_at[1], g_particle_at[2]);
            if (got)
                std::fprintf(pf2, "live %d, y %.2f to %.2f, mean speed %.2f m/s\n\n",
                             live, lo, hi, speed);
            else
                std::fprintf(pf2, "the pool could not be read back\n\n");
        }
        say(g_particle_emitted > 0, "the burst was emitted");
        say(got, "the pool read back");
        say(live > 0, "chips are alive after the flight");
        say(got && live > 0 && lo < g_particle_at[1],
            "at least one fell below where it was thrown");
        say(got && live > 0 && speed > 0.05f, "they are still moving");
        // on_hit (decision 3): a chip that lands throws a dust puff.
        // COUNTED BY KIND, not inferred from a total -- nothing else
        // spawns a dust puff during a capture, and `live - emitted`
        // also moves when a chip's life runs out or a burst is clipped
        // by a budget, so it answered a different question.
        //
        // It is an ASSERTION now, where it was a printed number: with
        // the landing bursts thrown from 0.9 m over real ground, chips
        // land by construction rather than by luck, and ~25 of them at
        // a 0.25 chance leave one run in a thousand with no puff. It
        // only stands down when there was no ground to throw at.
        // AT THE LANDING SITE, within a few metres of it. It was a
        // bare count once, with another burst of the same kind thrown
        // in front of the camera, so it said "yes" whether on_hit had
        // fired or not -- and it did go green with the collision never
        // recorded at all. Nothing else throws grit during a capture
        // (the boot does, and a shot has nobody walking), but the
        // place is the honest test and costs nothing to keep.
        const int puffs = g_renderer.particle_live_kind("grit", g_particle_land, 4.0f);
        if (pf2) {
            if (g_particle_landed)
                std::fprintf(pf2, "landing bursts thrown at (%.2f, %.2f, %.2f), %s\n",
                             g_particle_land[0], g_particle_land[1], g_particle_land[2],
                             g_particle_in_frame ? "in frame" : "under the camera, OUT of frame");
            else
                std::fprintf(pf2, "no ground within the near field's volume to land on\n");
            std::fprintf(pf2, "%d alive against %d emitted; sparks alive: %d of %d; "
                              "grit alive: %d in all, %d at the landing site\n",
                         live, g_particle_emitted,
                         g_renderer.particle_live_kind("spark"), g_particle_sparks,
                         g_renderer.particle_live_kind("grit"), puffs);
        }
        if (g_particle_landed)
            say(puffs > 0, "a chip landed and on_hit threw grit");

        // THE PIXELS. Everything above would stay green with the draw
        // call deleted -- the particles would exist, move and fall,
        // unseen -- which is the regression this whole mode is for. So
        // the same scene is shot again with the layer off and the two
        // are compared. Both captures settle the same world from the
        // same state, so what differs is the chips.
        int moved = 0;
        {
            std::vector<unsigned char> a, b2;
            auto slurp = [](const char* path, std::vector<unsigned char>& out) {
                FILE* f3 = std::fopen(path, "rb");
                if (!f3) return false;
                std::fseek(f3, 0, SEEK_END);
                const long n = std::ftell(f3);
                std::fseek(f3, 54, SEEK_SET);   // past the BMP header
                if (n <= 54) { std::fclose(f3); return false; }
                out.resize(size_t(n - 54));
                const size_t got2 = std::fread(out.data(), 1, out.size(), f3);
                std::fclose(f3);
                return got2 == out.size();
            };
            // AT THREE THRESHOLDS, because the first version of this
            // counted at 8 levels and got 74,976 pixels -- 8% of the
            // frame for seven chips that should cover about a
            // thousand. That count was the two captures' temporal
            // passes drifting, not the chips, and it would have passed
            // with the draw deleted: a guard measuring the wrong thing
            // is worse than none. A lit, opaque chip against terrain
            // moves a pixel by tens of levels; drift does not.
            auto diff = [&](const char* label, const char* with_path, const char* off_path,
                            int& near_lvl, int& mid, int& far_lvl) {
                near_lvl = mid = far_lvl = 0;
                std::vector<unsigned char> b3;
                if (!slurp(with_path, a) || !slurp(off_path, b3) ||
                    a.size() != b3.size())
                    return false;
                for (size_t i = 0; i + 2 < a.size(); i += 3) {
                    const int d0 = int(a[i]) - b3[i], d1 = int(a[i + 1]) - b3[i + 1],
                              d2 = int(a[i + 2]) - b3[i + 2];
                    const int e0 = d0 < 0 ? -d0 : d0, e1 = d1 < 0 ? -d1 : d1,
                              e2 = d2 < 0 ? -d2 : d2;
                    const int m = e0 > e1 ? (e0 > e2 ? e0 : e2) : (e1 > e2 ? e1 : e2);
                    if (m > 8) ++near_lvl;
                    if (m > 32) ++mid;
                    if (m > 96) ++far_lvl;
                }
                if (pf2) {
                    std::fprintf(pf2, "\nagainst the same shot %s:\n", label);
                    std::fprintf(pf2, "  %7d pixels differ by more than 8 levels  (mostly drift)\n", near_lvl);
                    std::fprintf(pf2, "  %7d by more than 32\n", mid);
                    std::fprintf(pf2, "  %7d by more than 96 levels\n", far_lvl);
                }
                return true;
            };

            // THREE captures, each compared with its NEIGHBOUR, and
            // the order is the whole trick. Successive captures of
            // one scene drift -- exposure, TAA, the clouds' resolve
            // and the near field's lists all keep evolving -- and the
            // drift GROWS with how far apart two captures are: 6
            // pixels over 96 levels between adjacent ones here, 226
            // two apart, which is as much as the chips themselves are
            // worth. Comparing both the first shot measured the
            // additive pass against a floor bigger than its signal,
            // and the check passed with the additive draw deleted.
            //
            //   A  everything on          A vs C: the ADDITIVE pass
            //   C  the additive pass off  C vs B: the CUTOUT pass
            //   B  the layer off
            //
            // so each pair is adjacent and each floor is the small one.
            //
            // AND THE SIMULATION IS FROZEN for C and B. Each capture
            // runs sixteen frames at the override's 1/20 s, so it
            // flies the burst another 0.8 s: without this, C shows the
            // chips somewhere else rather than the same chips without
            // their sparks, and A vs C counted the chips' own movement
            // -- 204 pixels, exactly the chips' number, with no spark
            // among them. dt 0 holds every particle where A left it,
            // so what differs between the three is only what is DRAWN.
            g_renderer.set_post_dt_override(0.0f);
            // THE ADDITIVE PAIR IS SHOT AT NIGHT, and that is forced by
            // what a spark is, not by convenience. A spark reads as an
            // ember only while its own luminance is within a stop or two
            // of where the exposure clips; beside a campfire at night
            // that is tens of nits, and tens of nits against a daylit
            // scene of thousands is nothing AT ANY EXPOSURE -- the ratio
            // is what matters and exposure cannot change it. Real sparks
            // are invisible at noon too. So the guard asks the question
            // where the answer exists: both captures of this pair at
            // 23:00, which is still a controlled A/B.
            //
            // THREE night captures now, not two, because the LIGHT a
            // shower casts (decision 7) is a third thing the layer's
            // own pixels cannot tell from the other two: the sparks
            // are drawn identically whether or not they illuminate
            // anything. Still adjacent in pairs:
            //
            //   N1 everything on          N1 vs N2: the LIGHT
            //   N2 the group light off    N2 vs N3: the ADDITIVE pass
            //   N3 ...and the additive pass off too
            //
            // The spark pair is shot with the light off in BOTH, which
            // changes nothing about it: the additive draw does not read
            // a local light.
            const float was_hour = g_renderer.time_of_day();
            g_renderer.set_time_of_day(23.0f);
            const std::string night_path = shot_path + ".night.bmp";
            std::string e6;
            const bool ok4 = g_renderer.capture(v, night_path.c_str(), e6);
            g_renderer.set_particle_lights(false);
            const std::string nolight_path = shot_path + ".nolight.bmp";
            std::string e7;
            const bool ok5 = g_renderer.capture(v, nolight_path.c_str(), e7);
            g_renderer.set_particles_additive(false);
            const std::string noadd_path = shot_path + ".noadditive.bmp";
            std::string e5;
            const bool ok3 = g_renderer.capture(v, noadd_path.c_str(), e5);
            g_renderer.set_particles_additive(true);
            g_renderer.set_particle_lights(true);
            g_renderer.set_time_of_day(was_hour);

            g_renderer.set_particles(false);
            const std::string off_path = shot_path + ".noparticles.bmp";
            std::string e4;
            const bool ok2 = g_renderer.capture(v, off_path.c_str(), e4);
            g_renderer.set_particles(true);

            // The additive pass ON ITS OWN. Both passes draw into the
            // same two targets, so the layer's own count cannot tell
            // them apart: it read 204 with the additive pass drawing
            // nothing at all, which is how "sparks are authored,
            // simulated and invisible" survived six measurements that
            // each concluded something false about the pipeline.
            int an = 0, amid = 0, afar = 0;
            const bool read_add = ok3 && ok5 &&
                                  diff("at 23:00, with the ADDITIVE pass off (the sparks)",
                                       nolight_path.c_str(), noadd_path.c_str(),
                                       an, amid, afar);
            if (pf2)
                std::fprintf(pf2, "  (%d sparks emitted)\n", g_particle_sparks);
            say(read_add, "the same scene shot again with the additive pass off");
            say(read_add && afar > 250, "the SPARKS are on the screen");

            // THE GROUP LIGHT (ADR-008 decision 7). Emissive and
            // illuminating are different things, and this pair is the
            // only place the difference shows: the sparks are drawn
            // the same in both captures, so every pixel that moves is
            // ground the shower lit.
            //
            // The UPPER bound matters as much as the lower one. A
            // light bright enough to shift auto-exposure would move
            // the WHOLE frame, which reads as an enormous count and
            // proves nothing about where the light went. A pool of
            // light is local; a metering shift is not.
            int ln = 0, lmid = 0, lfar = 0;
            const bool read_light = ok4 && ok5 &&
                                    diff("at 23:00, with the group light off (the LIGHT)",
                                         night_path.c_str(), nolight_path.c_str(),
                                         ln, lmid, lfar);
            const int frame_px = int(g_res_w) * int(g_res_h);
            if (pf2 && read_light)
                std::fprintf(pf2, "  the lit pixels are %.1f%% of the frame"
                                  " (a metering shift would be most of it)\n",
                             100.0 * double(lfar) / double(frame_px ? frame_px : 1));
            if (g_particle_lit_ok) {
                say(read_light, "the same scene shot again with the group light off");
                say(read_light && lfar > 200,
                    "the spark shower LIGHTS THE GROUND it is over");
                say(read_light && lfar < frame_px / 2,
                    "...locally, and not by moving the whole frame's exposure");
            } else if (pf2) {
                std::fprintf(pf2, "\nno ground in frame to light: the group light is"
                                  " unmeasured this run\n");
            }

            int near_lvl = 0, mid = 0;
            // The chips go back to being the SHOT against the layer
            // off, now that the additive pair has moved to its own
            // pair of night captures: those two are adjacent to each
            // other, and these two are adjacent to each other.
            const bool read_both = ok2 &&
                                   diff("with the layer off (the chips)",
                                        shot_path.c_str(), off_path.c_str(),
                                        near_lvl, mid, moved);
            say(read_both, "the same scene shot again with particles off");
            say(read_both && moved > 50, "the chips are ON THE SCREEN");
        }
        if (pf2) {
            std::fprintf(pf2, "\n%s\n", bad ? "FAILED" : "the draw has something to draw");
            std::fprintf(pf2, "\nThis is the one check in the engine that would go red if\n"
                              "the particle draw were deleted: every other test passes\n"
                              "with particles simulating unseen. What it does not judge is\n"
                              "whether they look right -- that is still the eye's.\n");
            std::fclose(pf2);
        }
        g_particle_fail = bad;
    }
    // --ambient-test: layer C's own guard (ADR-008 phase 5).
    //
    // Two things have to be true of an ambient field and neither is
    // visible in one still. It must DRAW -- the whole layer could be
    // simulating nothing, as the ballistic one did for a day -- and it
    // must STAND IN THE WORLD while the camera moves. The second is
    // the failure that matters: a field spawned relative to the camera
    // looks almost right in a still and is obviously wrong the moment
    // anyone walks, because the motes travel with you.
    //
    // So: four captures. At the camera and a metre to its right, each
    // with the field and without it. Differencing a pair gives that
    // view's MOTE MASK; the two masks are then compared. A field that
    // rides along with the camera puts its motes at the same pixels
    // from both places and the masks overlap almost entirely; a field
    // standing in the world is seen past by a metre, and the near
    // motes -- which are the big, bright ones -- move most. The
    // mutation is in the tree: BIOMES_AMBIENT_FOLLOW=1.
    if (std::string(cmdline ? cmdline : "").find("--ambient-test") != std::string::npos) {
        const engine::AmbientField& af = g_renderer.ambient_field();
        const std::string ap = shot_path + ".ambient.txt";
        FILE* afp = std::fopen(ap.c_str(), "w");
        int bad = 0;
        auto say = [&](bool good, const char* what) {
            if (!good) ++bad;
            if (afp) std::fprintf(afp, "  %-4s %s\n", good ? "ok" : "FAIL", what);
        };
        auto slurp = [](const std::string& path, std::vector<unsigned char>& out) {
            FILE* f3 = std::fopen(path.c_str(), "rb");
            if (!f3) return false;
            std::fseek(f3, 0, SEEK_END);
            const long n = std::ftell(f3);
            std::fseek(f3, 54, SEEK_SET);
            if (n <= 54) { std::fclose(f3); return false; }
            out.resize(size_t(n - 54));
            const size_t got = std::fread(out.data(), 1, out.size(), f3);
            std::fclose(f3);
            return got == out.size();
        };
        const std::string pa = shot_path + ".amb_a.bmp", pa0 = shot_path + ".amb_a_off.bmp";
        const std::string pn = shot_path + ".amb_a_off2.bmp";
        const std::string pb = shot_path + ".amb_b.bmp", pb0 = shot_path + ".amb_b_off.bmp";
        // A CLEAR SKY AND A LIGHT AIR, held: pollen is not in the air in the rain,
        // and the seed's own weather opens in a shower.
        g_world.weather().set_storm(0.0f);
        // And nothing else that stirs: the sward and the leaves moved as many
        // pixels between two pictures with no motes in them as the motes did.
        g_renderer.set_clouds(false);
        g_renderer.set_trees(false);
        g_renderer.set_foliage(false);
        g_renderer.set_undergrowth(false);
        std::string ea;
        bool got = g_renderer.capture(v, pa.c_str(), ea);
        if (afp) {
            std::fprintf(afp, "--ambient-test: layer C (ADR-008 phase 5), from (%.1f, %.1f, %.1f)\n\n",
                         g_camera.x, g_camera.y, g_camera.z);
            std::fprintf(afp, "%u motes drawn%s\n", af.live(),
                         std::getenv("BIOMES_AMBIENT_FOLLOW") ? "  (BIOMES_AMBIENT_FOLLOW: the mutant)" : "");
            for (size_t i = 0; i < af.states().size(); ++i)
                std::fprintf(afp, "  %-12s density %.3f -> %u motes\n", af.states()[i].id.c_str(),
                             af.states()[i].density, af.states()[i].live);
        }
        g_renderer.set_ambient_field(false);
        got = g_renderer.capture(v, pn.c_str(), ea) && got;     // thrown away: the last picture's motes are in it
        got = g_renderer.capture(v, pa0.c_str(), ea) && got;
        got = g_renderer.capture(v, pn.c_str(), ea) && got;     // the same again: what moves with no motes at all
        g_renderer.set_ambient_field(true);
        // A METRE TO THE RIGHT, and nothing else changed: same clock,
        // same weather, same look direction.
        float fwd[3], right[3], up2[3];
        g_camera.basis(fwd, right, up2);
        const float was[3] = {g_camera.x, g_camera.y, g_camera.z};
        g_camera.x += right[0]; g_camera.y += right[1]; g_camera.z += right[2];
        engine::ViewConstants v2 = {};
        fill_view(g_camera, g_res_w, g_res_h, v.time, v2);
        got = g_renderer.capture(v2, pb.c_str(), ea) && got;
        g_renderer.set_ambient_field(false);
        got = g_renderer.capture(v2, pb0.c_str(), ea) && got;
        got = g_renderer.capture(v2, pb0.c_str(), ea) && got;
        g_renderer.set_ambient_field(true);
        g_camera.x = was[0]; g_camera.y = was[1]; g_camera.z = was[2];

        std::vector<unsigned char> A, A0, N, B, B0;
        const bool read = got && slurp(pa, A) && slurp(pa0, A0) && slurp(pn, N) && N.size() == A0.size() && slurp(pb, B) && slurp(pb0, B0) &&
                          A.size() == A0.size() && B.size() == B0.size() && A.size() == B.size();
        // The two mote masks, and HOW WELL THEY LINE UP AT EACH SHIFT.
        //
        // The first version compared them at zero shift and asked for
        // little overlap. It did not work: 0.025 against the mutant's
        // 0.113, which is no separation worth a threshold -- a mote's
        // coverage is stochastic and its shading depends on where it
        // is, so even a field riding along with the camera does not
        // repaint the same pixels. What separates them is not HOW MUCH
        // the masks overlap but WHERE: a field that travels with the
        // camera lines up best at zero shift by construction, and a
        // field standing in the world lines up nowhere in particular,
        // because every mote moves by its own parallax. Measured:
        // 0.025 at zero against 0.057 sixteen pixels across for the
        // real one, 0.113 against 0.070 for the mutant.
        const int W = int(g_res_w), H = int(g_res_h);
        std::vector<unsigned char> ma;
        std::vector<int> b_pts;
        size_t na = 0, nb = 0, floor_n = 0;
        if (read && size_t(W) * size_t(H) * 3 == A.size()) {
            ma.assign(size_t(W) * size_t(H), 0);
            for (int i = 0; i < W * H; ++i) {
                auto moved = [&](const std::vector<unsigned char>& x,
                                 const std::vector<unsigned char>& y) {
                    const size_t o = size_t(i) * 3;
                    const int d0 = std::abs(int(x[o]) - int(y[o]));
                    const int d1 = std::abs(int(x[o + 1]) - int(y[o + 1]));
                    const int d2 = std::abs(int(x[o + 2]) - int(y[o + 2]));
                    return (d0 > d1 ? (d0 > d2 ? d0 : d2) : (d1 > d2 ? d1 : d2)) > 24;
                };
                if (moved(N, A0)) ++floor_n;
                if (moved(A, A0)) { ma[size_t(i)] = 1; ++na; }
                if (moved(B, B0)) { ++nb; b_pts.push_back(i); }
            }
        }
        const size_t least = na < nb ? na : nb;
        auto overlap_at = [&](int dx, int dy) {
            size_t n = 0;
            for (size_t q = 0; q < b_pts.size(); ++q) {
                const int x = (b_pts[q] % W) + dx, y = (b_pts[q] / W) + dy;
                if (x < 0 || y < 0 || x >= W || y >= H) continue;
                n += ma[size_t(y) * size_t(W) + size_t(x)];
            }
            return least ? double(n) / double(least) : 1.0;
        };
        double o_zero = 1.0, o_best = 0.0;
        int bx = 0, by = 0;
        if (least) {
            o_zero = overlap_at(0, 0);
            for (int dy = -6; dy <= 6; ++dy)
                for (int dx = -32; dx <= 32; ++dx) {
                    if (!dx && !dy) continue;
                    const double o = overlap_at(dx, dy);
                    if (o > o_best) { o_best = o; bx = dx; by = dy; }
                }
        }
        if (afp) {
            std::fprintf(afp, "\nmote pixels: %zu from here, %zu from a metre right; %zu move with no motes\n", na, nb, floor_n);
            std::fprintf(afp, "the masks line up %.4f at no shift at all, and %.4f at their"
                              " best shift (%d, %d)\n\n", o_zero, o_best, bx, by);
        }
        say(read, "four captures taken and read back");
        say(af.live() > 0, "the density field at this camera asks for motes");
        say(read && na > 150 && nb > 150 && na > 2 * floor_n && nb > 2 * floor_n,
            "motes are ON THE SCREEN from both places, over what moves without them");
        say(read && o_zero < o_best,
            "...and they STAYED IN THE WORLD: the two views line up no better at zero shift "
            "than anywhere else, where a field riding the camera lines up there best");
        if (afp) {
            std::fprintf(afp, "\n%s\n", bad ? "FAILED" : "the field is drawn and world-locked");
            std::fprintf(afp, "\nWhat this cannot see: whether a mote is in the RIGHT place,\n"
                              "only that it is not in the camera's. The closed form is in\n"
                              "ambient.hlsl and BIOMES_AMBIENT_FOLLOW is its mutant.\n");
            std::fclose(afp);
        }
        g_particle_fail += bad;
    }
    // --dig-play <n>: after the still has settled, n frames of play (a
    // simulated 1/60 s each) with a small dig at the view's middle every
    // sixth, each frame timed on the wall clock with its dig: what digging
    // costs while the world runs -- the sky-access flood forgetting and
    // searching again (sky_access.h). <shot>.digplay.txt.
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t at = cl.find("--dig-play ");
        if (ok && at != std::string::npos) {
            const int n = std::atoi(cl.c_str() + at + 11);
            float fwd[3], right[3], up[3];
            g_camera.basis(fwd, right, up);
            const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
            const engine::SkyAccess& sa = g_renderer.near_field().sky_access();
            const unsigned long long s0 = sa.searches(), c0 = sa.cells_searched(), r0 = sa.cells_reset();
            const double m0 = sa.ms();
            std::vector<double> ms;
            uint32_t h = 0x9E3779B9u;
            int hits = 0;
            float t = 0.0f;
            LARGE_INTEGER qf;
            QueryPerformanceFrequency(&qf);
            for (int i = 0; i < n; ++i) {
                LARGE_INTEGER q0, q1;
                QueryPerformanceCounter(&q0);
                if (i % 6 == 0) {
                    h = h * 1664525u + 1013904223u;
                    const float jx = (float(h >> 8) / 16777216.0f - 0.5f) * 120.0f;
                    h = h * 1664525u + 1013904223u;
                    const float jy = (float(h >> 8) / 16777216.0f - 0.5f) * 120.0f;
                    const float nx = jx / (0.5f * g_res_w), ny = -jy / (0.5f * g_res_h);
                    float d[3];
                    for (int k = 0; k < 3; ++k)
                        d[k] = fwd[k] + right[k] * nx * v.tan_half_fov * v.aspect + up[k] * ny * v.tan_half_fov;
                    const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    for (int k = 0; k < 3; ++k) d[k] /= dl;
                    if (g_world.dig_aimed(eye, d, kDigReach, 1.0f).dug) ++hits;
                }
                t += 1.0f / 60.0f;
                fill_view(g_camera, g_res_w, g_res_h, t, v);
                g_renderer.step_offscreen(v);
                QueryPerformanceCounter(&q1);
                ms.push_back(double(q1.QuadPart - q0.QuadPart) * 1000.0 / double(qf.QuadPart));
            }
            g_renderer.flush();
            std::vector<double> sorted = ms;
            std::sort(sorted.begin(), sorted.end());
            double sum = 0.0;
            for (double x : ms) sum += x;
            if (FILE* df = std::fopen((shot_path + ".digplay.txt").c_str(), "w")) {
                std::fprintf(df, "dig play: %d frames, %d of %d digs landed\n", n, hits, (n + 5) / 6);
                if (!sorted.empty())
                    std::fprintf(df, "frame (wall clock, dig included): mean %.2f ms, 99th %.2f ms, worst %.2f ms\n",
                                 sum / double(ms.size()), sorted[(sorted.size() * 99) / 100], sorted.back());
                std::fprintf(df, "sky access over it: %llu searches, %llu cells searched, %llu cells forgotten, %.0f ms "
                                 "on its thread; %zu requests still queued at the end\n",
                             sa.searches() - s0, sa.cells_searched() - c0, sa.cells_reset() - r0, sa.ms() - m0,
                             sa.queued());
                std::fclose(df);
            }
        }
    }
    // --adapt-test (with --dig-tunnel): the eye's adaptation, timed. From
    // 10 m outside the tunnel's entrance in daylight (3 s), down it and
    // 20 m in at walking pace, holding there for 75 s, then back out --
    // every frame a simulated 1/30 s, so the curve does not depend on how
    // fast this renders. build/adapt_test.txt: time, where, the meter's
    // target and the adapted EV100, every 0.1 s.
    if (ok && g_tunnel.dug && std::string(cmdline).find("--adapt-test") != std::string::npos) {
        const float step = 1.0f / 30.0f;
        g_renderer.set_post_dt_override(step);
        FILE* af = std::fopen("build/adapt_test.txt", "w");
        if (af) std::fprintf(af, "t_s  phase  metres_in  target_EV100  adapted_EV100  light_presence  p10_nits  p90_nits\n");
        const TestTunnel& tt = g_tunnel;
        // Where the camera is, metres along the tunnel's axis from its
        // entrance (negative: back up the ramp and out on the surface).
        auto place = [&](float m) {
            g_camera.x = tt.x0 + tt.fx * m;
            g_camera.z = tt.z0 + tt.fz * m;
            const float ground = g_world.ground().height(g_camera.x, g_camera.z);
            const float in_tunnel = tt.floor_y + 1.4f;
            // On the ramp the floor rises 1/20 of the depth a metre.
            const float ramp = tt.floor_y + 1.4f + (tt.h0 - tt.floor_y) * (-m / 20.0f);
            g_camera.y = m >= 0.0f ? in_tunnel : (m > -20.0f ? ramp : ground + 1.6f);
            g_camera.yaw = std::atan2(tt.fx, tt.fz);
            g_camera.pitch = -0.05f;
        };
        float t = 0.0f;
        int frame = 0;
        auto run = [&](const char* phase, float seconds, float from, float to) {
            const int n = int(seconds / step + 0.5f);
            for (int i = 0; i < n; ++i) {
                const float m = from + (to - from) * (float(i + 1) / float(n));
                place(m);
                t += step;
                fill_view(g_camera, g_res_w, g_res_h, t, v);
                g_renderer.step_offscreen(v);
                const float* ex = g_renderer.live_exposure();
                if (af)
                    std::fprintf(af, "%6.2f  %-5s  %6.1f  %6.2f  %6.2f  %4.2f  %8.4f %8.4f\n", t, phase, m,
                                 ex[3] + 3.0f, ex[2], g_renderer.light_presence(), ex[4], ex[5]);
                ++frame;
            }
        };
        run("out", 3.0f, -30.0f, -30.0f);     // on the surface, adapted to the day
        run("in", 6.0f, -30.0f, 20.0f);       // down the ramp and in, ~8 m/s
        run("hold", 75.0f, 20.0f, 20.0f);     // standing 20 m in
        run("back", 6.0f, 20.0f, -30.0f);     // out again
        run("out", 4.0f, -30.0f, -30.0f);
        if (af) std::fclose(af);
        g_renderer.set_post_dt_override(-1.0f);
    }

    // --mushroom-test: the cluster of glowing mushrooms nearest the
    // still's camera, seen from a metre over it (build/mushroom_before.bmp),
    // then picked one by one by aiming the camera's ray at each cap as E
    // would, and seen again (build/mushroom_after.bmp). The light that
    // cluster gave goes with them. build/mushroom_test.txt says what.
    {
        const std::string cl = cmdline ? cmdline : "";
        if (ok && cl.find("--mushroom-test") != std::string::npos) {
            engine::GlowMushrooms& gm = g_renderer.mushrooms();
            FILE* mf = std::fopen("build/mushroom_test.txt", "w");
            const float p[3] = {g_camera.x, g_camera.y, g_camera.z};
            float c[3];
            if (!gm.nearest(p, c)) {
                if (mf) std::fprintf(mf, "no cluster populated near (%.1f, %.1f, %.1f)\n", p[0], p[1], p[2]);
            } else {
                g_camera.x = c[0] - 0.9f; g_camera.y = c[1] + 1.0f; g_camera.z = c[2];
                g_camera.yaw = 1.5708f; g_camera.pitch = -0.85f;   // +x, towards it
                fill_view(g_camera, g_res_w, g_res_h, 0.0f, v);
                ok = g_renderer.capture(v, "build/mushroom_before.bmp", error);
                std::vector<engine::LocalLight> lit;
                gm.lights(v.cam_pos, lit);
                std::vector<float> caps;
                gm.targets_near(c, 1.5f, caps);
                const size_t before = gm.picked();
                const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
                // A ray at nothing first: straight up, into the roof.
                const float upd[3] = {0.0f, 1.0f, 0.0f};
                const bool miss = g_renderer.pick_mushroom(eye, upd, eye, kPickReach);
                int aimed = 0, got = 0;
                for (size_t k = 0; k + 2 < caps.size(); k += 3) {
                    float d[3] = {caps[k] - eye[0], caps[k + 1] - eye[1], caps[k + 2] - eye[2]};
                    const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    for (int q = 0; q < 3; ++q) d[q] /= l;
                    ++aimed;
                    if (g_renderer.pick_mushroom(eye, d, eye, kPickReach)) ++got;
                }
                std::vector<engine::LocalLight> lit_after;
                gm.lights(v.cam_pos, lit_after);
                float lm0 = 0.0f, lm1 = 0.0f;
                for (const engine::LocalLight& l : lit) lm0 += l.lumens;
                for (const engine::LocalLight& l : lit_after) lm1 += l.lumens;
                if (ok) ok = g_renderer.capture(v, "build/mushroom_after.bmp", error);
                if (mf)
                    std::fprintf(mf, "cluster at (%.1f, %.1f, %.1f), camera (%.2f, %.2f, %.2f)\n"
                                     "a ray at the roof picked %s; aimed at %d caps within 1.5 m, picked %d "
                                     "(total picked %zu -> %zu)\n"
                                     "cluster lights within reach: %zu (%.1f lm) before, %zu (%.1f lm) after\n",
                                 c[0], c[1], c[2], eye[0], eye[1], eye[2], miss ? "ONE (wrong)" : "nothing",
                                 aimed, got, before, gm.picked(), lit.size(), lm0, lit_after.size(), lm1);
            }
            if (mf) std::fclose(mf);
        }
    }

    // --cave-walk <k>: the k-th placed cave nearest the still's camera,
    // walked into as play would -- never settled. From 50 m outside the
    // mouth, along the capsules' axis to the chamber's middle at 3 m/s,
    // every frame a simulated 1/30 s. build/cave_walk.txt logs where,
    // the meter's 10th/90th percentiles in nits and the adapted EV100
    // every frame; build/cavewalk_NN.bmp is a raw frame every 1.5 s.
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t cw = cl.find("--cave-walk ");
        const worldgen::SeedWorld& sw = g_world.ground().world();
        if (ok && cw != std::string::npos && !sw.caves.empty()) {
            const int want = std::atoi(cl.c_str() + cw + 12);
            std::vector<std::pair<float, size_t> > order;
            for (size_t i = 0; i < sw.caves.size(); ++i) {
                const float dx = sw.caves[i].x - g_camera.x, dz = sw.caves[i].z - g_camera.z;
                order.push_back(std::make_pair(dx * dx + dz * dz, i));
            }
            std::sort(order.begin(), order.end());
            const worldgen::SeedWorld::Cave& c = sw.caves[order[size_t(want) % order.size()].second];
            // The path: outside, the mouth at eye height, then every
            // tunnel capsule's far end (the last three capsules are the
            // chamber's own), then the chamber's middle.
            std::vector<float> px, py, pz;
            auto add = [&](float x, float y, float z) { px.push_back(x); py.push_back(y); pz.push_back(z); };
            const float ox = c.x - c.hx * 50.0f, oz = c.z - c.hz * 50.0f;
            add(ox, g_world.ground().height(ox, oz) + 1.6f, oz);
            add(c.x, c.y + 1.6f, c.z);
            for (int k = 1; k < c.seg_count - 3; ++k) {
                const worldgen::SeedWorld::EntranceSeg& e = sw.entrances[size_t(c.seg_begin + k)];
                add(e.bx, e.by, e.bz);
            }
            add(c.cx, c.floor_y + 1.6f, c.cz);
            const float step = 1.0f / 30.0f, speed = 3.0f;
            g_renderer.set_post_dt_override(step);
            g_renderer.set_capture_raw(true);
            FILE* wf = std::fopen("build/cave_walk.txt", "w");
            if (wf) std::fprintf(wf, "cave %s, mouth (%.1f, %.1f, %.1f), floor %.1f m down, %zu path points\n"
                                     "t_s  metres  x y z  target_EV100  adapted_EV100  p10_nits  p90_nits  frame\n",
                                 g_world.ground().table()[size_t(c.biome)].name.c_str(), c.x, c.y, c.z,
                                 c.y - c.floor_y, px.size());
            float t = 0.0f, walked = 0.0f, next_shot = 0.0f;
            int shot = 0;
            for (size_t k = 0; k + 1 < px.size() && ok; ++k) {
                const float dx = px[k + 1] - px[k], dy = py[k + 1] - py[k], dz = pz[k + 1] - pz[k];
                const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
                const int n = (std::max)(1, int(len / (speed * step) + 0.5f));
                const float hl = std::sqrt(dx * dx + dz * dz);
                for (int i = 0; i < n && ok; ++i) {
                    const float u = float(i + 1) / float(n);
                    g_camera.x = px[k] + dx * u; g_camera.y = py[k] + dy * u; g_camera.z = pz[k] + dz * u;
                    if (hl > 0.1f) g_camera.yaw = std::atan2(dx, dz);
                    g_camera.pitch = hl > 0.1f ? 0.6f * std::atan2(dy, hl) : 0.0f;
                    t += step;
                    walked += len / float(n);
                    fill_view(g_camera, g_res_w, g_res_h, t, v);
                    int saved = -1;
                    if (t >= next_shot) {
                        char p[64];
                        std::snprintf(p, sizeof p, "build/cavewalk_%02d.bmp", shot);
                        ok = g_renderer.capture(v, p, error);
                        saved = shot++;
                        next_shot += 1.5f;
                    } else {
                        g_renderer.step_offscreen(v);
                    }
                    const float* ex = g_renderer.live_exposure();
                    if (wf)
                        std::fprintf(wf, "%6.2f %6.1f  %.1f %.1f %.1f  %6.2f %6.2f  %9.5f %9.5f  %d\n", t, walked,
                                     g_camera.x, g_camera.y, g_camera.z, ex[3] + 3.0f, ex[2], ex[4], ex[5], saved);
                }
            }
            if (wf) std::fclose(wf);
            g_renderer.set_capture_raw(false);
            g_renderer.set_post_dt_override(-1.0f);
        }
    }

    // --clock-jump <hours> [seconds] [ramp]: how fast the light under the
    // ground follows the clock. After the still, 2 s at its hour, then the
    // clock jumps to <hours> -- or with [ramp] seconds, runs there
    // evenly over them, as H does -- and holds for [seconds] (10) after
    // it. Every frame a
    // simulated 1/30 s, the camera still. build/time_jump.txt: time, hour,
    // the meter's target and adapted EV100, its 10th and 90th percentiles
    // in nits (exposure-independent), every frame.
    {
        const std::string cl = cmdline ? cmdline : "";
        const size_t tj = cl.find("--clock-jump ");
        if (ok && tj != std::string::npos) {
            float to = 23.0f, secs = 10.0f, ramp = 0.0f;
            std::sscanf(cl.c_str() + tj + 13, "%f %f %f", &to, &secs, &ramp);
            if (secs <= 0.0f || secs > 300.0f) secs = 10.0f;
            const float step = 1.0f / 30.0f;
            g_renderer.set_post_dt_override(step);
            FILE* jf = std::fopen("build/time_jump.txt", "w");
            if (jf) std::fprintf(jf, "t_s  hour  target_EV100  adapted_EV100  p10_nits  p90_nits\n");
            float t = 0.0f;
            auto run = [&](float seconds) {
                const int n = int(seconds / step + 0.5f);
                for (int i = 0; i < n; ++i) {
                    t += step;
                    fill_view(g_camera, g_res_w, g_res_h, t, v);
                    g_renderer.step_offscreen(v);
                    const float* ex = g_renderer.live_exposure();
                    if (jf)
                        std::fprintf(jf, "%6.3f  %5.2f  %6.2f  %6.2f  %9.5f %9.5f\n", t, g_renderer.time_of_day(),
                                     ex[3] + 3.0f, ex[2], ex[4], ex[5]);
                }
            };
            run(2.0f);
            if (ramp > 0.0f) {
                // Forward through midnight if need be, as the clock runs.
                const float from = g_renderer.time_of_day();
                const float span = std::fmod(to - from + 24.0f, 24.0f);
                const int n = int(ramp / step + 0.5f);
                for (int i = 0; i < n; ++i) {
                    g_renderer.set_time_of_day(from + span * float(i + 1) / float(n));
                    run(step);
                }
            }
            g_renderer.set_time_of_day(to);
            run(secs);
            if (jf) std::fclose(jf);
            g_renderer.set_post_dt_override(-1.0f);
        }
    }

    // --write-snapshot: the still's scene as an F8 snapshot (the window's
    // key, headless), its folder named in build/last_snapshot.txt.
    if (ok && std::string(cmdline).find("--write-snapshot") != std::string::npos) {
        const std::string dir = write_snapshot(v);
        if (FILE* lf = std::fopen("build/last_snapshot.txt", "w")) {
            std::fprintf(lf, "%s\n", dir.c_str());
            std::fclose(lf);
        }
    }
    {
        // --shake <frames> [raw]: a still camera through a session's
        // worth of frames with the clock running, then `raw`
        // consecutive raw frames (8 by default), build/shake_000.bmp
        // onward, to measure whether the image moves while the camera
        // does not.
        // EIGHT CANNOT SEE A PERIOD, which is why the second number
        // exists (2026-12-03). A built scene's per-frame change turned
        // out to be a deterministic waveform rather than noise -- the
        // same shape at every loop gain, untouched by sixteen times
        // the probes' memory -- and eight samples cannot say what its
        // period is, which is the one thing that names the cadence
        // driving it.
        const std::string cl = cmdline ? cmdline : "";
        const size_t sk = cl.find("--shake ");
        if (ok && sk != std::string::npos) {
            const int n = std::atoi(cl.c_str() + sk + 8);
            int raw_n = 8;
            {
                // The optional second number, on --shake's own argument
                // and nothing else's: step past the first integer and
                // read one more if it is there.
                const char* q = cl.c_str() + sk + 8;
                while (*q == ' ') ++q;
                while (*q >= '0' && *q <= '9') ++q;
                while (*q == ' ') ++q;
                if (*q >= '0' && *q <= '9') raw_n = std::atoi(q);
            }
            raw_n = raw_n < 1 ? 1 : (raw_n > 256 ? 256 : raw_n);
            float t = 0.0f;
            // Per frame: what the streamer did with the camera still.
            FILE* sl = std::fopen("build/shake.txt", "w");
            if (sl) std::fprintf(sl, "frame meshed pending held fading_in resident free\n");
            auto log_frame = [&](int i) {
                if (!sl) return;
                const engine::FrameStats s = g_renderer.stats();
                const engine::Streamer& sm = g_renderer.streamer();
                std::fprintf(sl, "%d %u %zu %zu %zu %zu %zu\n", i, s.meshed_this_frame, s.pending,
                             sm.held_count(), sm.fading_in_count(), s.resident, s.free_slots);
            };
            for (int i = 0; i < n; ++i) {
                t += 1.0f / 60.0f;
                fill_view(g_camera, g_res_w, g_res_h, t, v);
                g_renderer.step_offscreen(v);
                log_frame(i);
            }
            g_renderer.set_capture_raw(true);
            for (int i = 0; i < raw_n && ok; ++i) {
                t += 1.0f / 60.0f;
                fill_view(g_camera, g_res_w, g_res_h, t, v);
                char p[64];
                std::snprintf(p, sizeof p, "build/shake_%03d.bmp", i);
                ok = g_renderer.capture(v, p, error);
                log_frame(n + i);
            }
            g_renderer.set_capture_raw(false);
            if (sl) std::fclose(sl);
        }
    }
    {
        // --cloud-flicker <seconds> [t0] [step_s] [keep] [drift]: the clouds'
        // shadow as the game runs it -- the frame clock at 60 Hz from
        // `t0` and the hour at the day's own rate, moved in `step_s` game
        // seconds (0, the default: every frame, as play does; 6 as it did) -- with the
        // camera still. <shot>.flicker.txt: every frame, the hour and the
        // beam's share at 49 ground points 60 m apart round the camera.
        // `keep` also writes that many frames from the start as
        // <shot>.f000.bmp onward. `drift` moves the camera sideways, m/s: a
        // crawl is enough to walk the shadow maps across their texels.
        const std::string cl = cmdline ? cmdline : "";
        const size_t cf = cl.find("--cloud-flicker ");
        if (ok && cf != std::string::npos) {
            float secs = 10.0f, t0 = 0.0f, step = 0.0f;
            float drift = 0.0f;
            int keep = 0;
            std::sscanf(cl.c_str() + cf + 16, "%f %f %f %d %f", &secs, &t0, &step, &keep, &drift);
            const double rate = 86400.0 / (30.0 * 60.0);   // items.json's day of 30 minutes
            const double h0 = double(g_renderer.time_of_day());
            FILE* ff = std::fopen((shot_path + ".flicker.txt").c_str(), "w");
            g_renderer.set_capture_raw(true);
            g_renderer.set_post_dt_override(1.0f / 30.0f);
            const int n = int(secs * 60.0f), warm = 60;
            for (int i = -warm; i < n && ok; ++i) {
                const double ts = double(i) / 60.0;
                const double gs = h0 * 3600.0 + ts * rate;
                g_renderer.set_time_of_day(step <= 0.0f ? float(gs / 3600.0)
                                                        : float(std::floor(gs / step) * step / 3600.0));
                g_camera.x += std::cos(g_camera.yaw) * drift / 60.0f;
                g_camera.z -= std::sin(g_camera.yaw) * drift / 60.0f;
                fill_view(g_camera, g_res_w, g_res_h, float(double(t0) + ts), v);
                if (i < -2) { g_renderer.step_offscreen(v); continue; }
                char fn[16] = ".frame.bmp";
                if (i >= 0 && i < keep) std::snprintf(fn, sizeof fn, ".f%03d.bmp", i);
                ok = g_renderer.capture(v, (shot_path + fn).c_str(), error);
                if (!ff || i < 0) continue;
                std::fprintf(ff, "%.5f %.6f", double(t0) + ts, g_renderer.time_of_day());
                for (int k = 0; k < 49; ++k) {
                    float q[3] = {g_camera.x + float(k % 7 - 3) * 60.0f, 0.0f, g_camera.z + float(k / 7 - 3) * 60.0f};
                    q[1] = (std::max)(0.0f, g_world.ground().height(q[0], q[2]));
                    std::fprintf(ff, " %.4f", g_renderer.cloud_beam_at(q));
                }
                std::fprintf(ff, "\n");
            }
            if (ff) std::fclose(ff);
            g_renderer.set_capture_raw(false);
            g_renderer.set_post_dt_override(-1.0f);
        }
    }
    {
        // --gpu-profile [frames]: where a still's GPU time goes, pass by
        // pass, and how much the tree pass overdraws. Writes
        // <shot>.gpu.txt and <shot>.overdraw.bmp. The camera stays still
        // and the clock runs, as in --shake.
        const std::string cl = cmdline ? cmdline : "";
        const size_t gp = cl.find("--gpu-profile");
        if (ok && gp != std::string::npos) {
            int n = 120;
            {
                const size_t q = cl.find_first_not_of(" \t", gp + 13);
                if (q != std::string::npos && cl[q] != '-') n = std::atoi(cl.c_str() + q);
                if (n < 8) n = 120;
            }
            engine::GpuProfiler& prof = g_renderer.profiler();
            float t = 0.0f;
            auto run = [&](int frames) {
                for (int i = 0; i < frames; ++i) {
                    t += 1.0f / 60.0f;
                    fill_view(g_camera, g_res_w, g_res_h, t, v);
                    // What presses on the water (a raft put with --put
                    // raft), so the wakes' solver runs and is timed.
                    wake_sources_frame(1.0f / 60.0f);
                    g_renderer.step_offscreen(v);
                }
            };
            run(30);   // settle the streamers, the history, the exposure
            // The frame as it runs: first and last marks only.
            g_renderer.set_profiling(true);
            prof.set_detail(false);
            prof.reset(2);
            LARGE_INTEGER w0, w1, wf;
            QueryPerformanceFrequency(&wf);
            QueryPerformanceCounter(&w0);
            run(n);
            g_renderer.flush();
            QueryPerformanceCounter(&w1);
            const double wall_ms = double(w1.QuadPart - w0.QuadPart) * 1000.0 / double(wf.QuadPart) / n;
            prof.harvest_all();
            const unsigned whole_frames = prof.frames();
            const double whole_ms = whole_frames ? prof.total_ms() / whole_frames : 0.0;
            // Pass by pass, serialised.
            prof.set_detail(true);
            prof.reset(2);
            const unsigned long long nf_probes0 = g_renderer.near_field().probes_traced();
            run(n);
            const double nf_probes_frame = double(g_renderer.near_field().probes_traced() - nf_probes0) / n;
            g_renderer.flush();
            prof.harvest_all();
            g_renderer.set_profiling(false);
            const unsigned pf = prof.frames() ? prof.frames() : 1u;
            const double W = g_res_w, H = g_res_h;
            const std::string gpath = shot_path + ".gpu.txt";
            FILE* gf = std::fopen(gpath.c_str(), "w");
            if (gf) {
                std::fprintf(gf, "gpu profile: %.0f x %.0f, camera (%.1f, %.1f, %.1f) yaw %.2f pitch %.2f, %d frames each\n",
                             W, H, g_camera.x, g_camera.y, g_camera.z, g_camera.yaw, g_camera.pitch, n);
                std::fprintf(gf, "frame, as it runs (first to last mark, passes overlapping): %.3f ms over %u frames\n",
                             whole_ms, whole_frames);
                std::fprintf(gf, "frame, wall clock (CPU and GPU, a still's frame waits for the GPU): %.3f ms\n",
                             wall_ms);
                std::fprintf(gf, "frame, every pass serialised by a barrier:                  %.3f ms over %u frames\n\n",
                             prof.total_ms() / pf, prof.frames());
                std::fprintf(gf, "near field: %.0f probes listed by the CPU a frame%s; live, traced every frame: %u fine, %u coarse\n\n",
                             nf_probes_frame, std::getenv("BIOMES_NF_PLAY") ? " (BIOMES_NF_PLAY: play's schedule)" : "",
                             g_renderer.near_field().live_fine(), g_renderer.near_field().live_coarse());
                {
                    const engine::SkyAccess& sa = g_renderer.near_field().sky_access();
                    std::fprintf(gf, "sky access: %zu bricks, %llu searches, %llu cells searched (%llu answered "
                                     "no sky), %llu evaluated, %.0f ms of CPU in all; the camera %d m from the "
                                     "sky by path (255 none), darkness %.3f; %d blocks not answered yet\n\n",
                                 sa.bricks(), sa.searches(), sa.cells_searched(), sa.cells_no_sky(),
                                 sa.cells_evaluated(), sa.ms(), g_renderer.near_field().camera_sky_dist(),
                                 g_renderer.near_field().camera_dark(), g_renderer.near_field().sky_unlabelled());
                    std::fprintf(gf, "sky access, camera cell: state %d, its column's sky floor %d\n\n",
                                 sa.dbg_cam_st_.load(), sa.dbg_cam_floor_.load());
                }
                std::fprintf(gf, "%-58s %9s %9s %7s\n", "pass (named by the mark that ends it)", "ms/frame", "max ms", "frames");
                double sum = 0.0;
                const std::vector<std::pair<std::string, engine::GpuProfiler::Segment> > segs = prof.ordered_segments();
                for (size_t i = 0; i < segs.size(); ++i) {
                    const double ms = segs[i].second.ms / pf;
                    sum += ms;
                    std::fprintf(gf, "%-58s %9.3f %9.3f %7u\n", segs[i].first.c_str(), ms, segs[i].second.ms_max,
                                 segs[i].second.frames);
                }
                // Groups, for the headline.
                double g_trees = 0.0, g_shadow_trees = 0.0, g_shadow_terrain = 0.0, g_foliage = 0.0, g_terrain = 0.0;
                for (size_t i = 0; i < segs.size(); ++i) {
                    const std::string& nm = segs[i].first;
                    const double ms = segs[i].second.ms / pf;
                    if (nm.compare(0, 6, "trees ") == 0) g_trees += ms;
                    if (nm.compare(0, 8, "shadow c") == 0 && nm.find("trees") != std::string::npos) g_shadow_trees += ms;
                    if (nm.compare(0, 8, "shadow c") == 0 && nm.find("terrain") != std::string::npos) g_shadow_terrain += ms;
                    if (nm == "foliage") g_foliage += ms;
                    if (nm == "terrain") g_terrain += ms;
                }
                std::fprintf(gf, "\nsum of passes %.3f ms. Groups: trees (camera) %.3f ms; tree shadow casters %.3f ms; "
                                 "terrain + rocks shadow casters %.3f ms; foliage %.3f ms; terrain %.3f ms\n",
                             sum, g_trees, g_shadow_trees, g_shadow_terrain, g_foliage, g_terrain);
                std::fprintf(gf, "\npipeline statistics, per frame it ran (PS invocations: the overdraw PAID, after early depth)\n");
                std::fprintf(gf, "%-28s %12s %12s %12s %14s %10s %7s\n", "draws", "VS inv", "prims in", "prims raster",
                             "PS invocations", "per pixel", "frames");
                const std::vector<std::pair<std::string, engine::GpuProfiler::Stat> > sts = prof.ordered_stats();
                for (size_t i = 0; i < sts.size(); ++i) {
                    const engine::GpuProfiler::Stat& st2 = sts[i].second;
                    const double f = st2.frames ? double(st2.frames) : 1.0;
                    std::fprintf(gf, "%-28s %12.0f %12.0f %12.0f %14.0f %10.3f %7u\n", sts[i].first.c_str(), st2.vs / f,
                                 st2.ia_prims / f, st2.c_prims / f, st2.ps / f, st2.ps / f / (W * H), st2.frames);
                }
            }
            // One frame through the counting shaders.
            std::vector<uint32_t> od;
            std::string oerr;
            if (g_renderer.tree_overdraw_begin(oerr)) {
                run(1);
                g_renderer.tree_overdraw_read(od, oerr);
            }
            const size_t px = size_t(W) * size_t(H);
            if (gf && od.size() == px * 2) {
                double inv = 0, surv = 0, leaf = 0, imp = 0;
                size_t touched = 0, covered = 0;
                unsigned max_inv = 0, max_surv = 0;
                size_t hist[7] = {0, 0, 0, 0, 0, 0, 0};   // survived: 1, 2, 3-4, 5-8, 9-16, 17-32, 33+
                std::vector<unsigned char> bgr(px * 3, 0);
                for (size_t i = 0; i < px; ++i) {
                    const unsigned a = od[i * 2] & 0xFFFFu, b = od[i * 2] >> 16;
                    const unsigned c = od[i * 2 + 1] & 0xFFFFu, d = od[i * 2 + 1] >> 16;
                    inv += a; surv += b; leaf += c; imp += d;
                    if (a) ++touched;
                    if (b) ++covered;
                    max_inv = (std::max)(max_inv, a);
                    max_surv = (std::max)(max_surv, b);
                    if (b) {
                        const int k = b <= 1 ? 0 : b <= 2 ? 1 : b <= 4 ? 2 : b <= 8 ? 3 : b <= 16 ? 4 : b <= 32 ? 5 : 6;
                        ++hist[k];
                    }
                    // Heat: the rasterised layers, black 0, blue 1, green 4,
                    // yellow 8, red 16, white 32+.
                    const float l = a == 0 ? 0.0f : std::log2(float(a)) / 5.0f;
                    float r = 0, g = 0, bl = 0;
                    if (a) {
                        if (l < 0.4f) { bl = 1.0f - l / 0.4f; g = l / 0.4f; }
                        else if (l < 0.6f) { g = 1.0f; r = (l - 0.4f) / 0.2f; }
                        else if (l < 0.8f) { r = 1.0f; g = 1.0f - (l - 0.6f) / 0.2f; }
                        else { r = 1.0f; g = bl = (std::min)(1.0f, (l - 0.8f) / 0.2f); }
                        r = 0.15f + 0.85f * r; g = 0.15f + 0.85f * g; bl = 0.15f + 0.85f * bl;
                    }
                    const size_t x = i % size_t(W), y = i / size_t(W);
                    const size_t o = ((size_t(H) - 1 - y) * size_t(W) + x) * 3;   // BMP rows run bottom-up
                    bgr[o + 0] = (unsigned char)(bl * 255.0f);
                    bgr[o + 1] = (unsigned char)(g * 255.0f);
                    bgr[o + 2] = (unsigned char)(r * 255.0f);
                }
                const double cov = covered ? double(covered) : 1.0;
                std::fprintf(gf, "\ntree overdraw, camera pass, one frame (counting shaders: late depth, so every "
                                 "rasterised fragment runs)\n");
                std::fprintf(gf, "  fragments rasterised %.0f (%.2f per screen pixel, %.2f per touched pixel, max %u); "
                                 "touched %.1f%% of the screen\n",
                             inv, inv / double(px), touched ? inv / double(touched) : 0.0, max_inv,
                             100.0 * double(touched) / double(px));
                std::fprintf(gf, "  survived coverage + dither %.0f (%.1f%% of rasterised): leaf cards %.0f, impostors %.0f, "
                                 "bark %.0f\n", surv, inv > 0 ? 100.0 * surv / inv : 0.0, leaf, imp, surv - leaf - imp);
                std::fprintf(gf, "  covered pixels %.1f%% of the screen; survivors per covered pixel %.2f (max %u) -- "
                                 "a depth prepass would shade ~1\n",
                             100.0 * double(covered) / double(px), surv / cov, max_surv);
                std::fprintf(gf, "  survivors per covered pixel: 1: %.1f%%, 2: %.1f%%, 3-4: %.1f%%, 5-8: %.1f%%, 9-16: %.1f%%, "
                                 "17-32: %.1f%%, 33+: %.1f%%\n",
                             100.0 * hist[0] / cov, 100.0 * hist[1] / cov, 100.0 * hist[2] / cov, 100.0 * hist[3] / cov,
                             100.0 * hist[4] / cov, 100.0 * hist[5] / cov, 100.0 * hist[6] / cov);
                const std::string hp = shot_path + ".overdraw.bmp";
                FILE* bf = std::fopen(hp.c_str(), "wb");
                if (bf) {
                    const int w = int(W), h = int(H);
                    const int row = (w * 3 + 3) & ~3;
                    const unsigned size = 54u + unsigned(row) * unsigned(h);
                    unsigned char hd[54] = {'B', 'M'};
                    auto put32 = [&](int at, unsigned val) {
                        for (int k = 0; k < 4; ++k) hd[at + k] = (unsigned char)(val >> (8 * k));
                    };
                    put32(2, size); put32(10, 54); put32(14, 40); put32(18, unsigned(w)); put32(22, unsigned(h));
                    hd[26] = 1; hd[28] = 24;
                    std::fwrite(hd, 1, 54, bf);
                    const unsigned char pad[3] = {0, 0, 0};
                    for (int y = 0; y < h; ++y) {
                        std::fwrite(&bgr[size_t(y) * size_t(w) * 3], 1, size_t(w) * 3, bf);
                        std::fwrite(pad, 1, size_t(row - w * 3), bf);
                    }
                    std::fclose(bf);
                    std::fprintf(gf, "  heat map of rasterised layers: %s (black 0, blue 1, green 4, yellow 8, red 16, "
                                     "white 32+)\n", hp.c_str());
                }
            } else if (gf) {
                std::fprintf(gf, "\ntree overdraw: not measured (%s)\n", oerr.empty() ? "no trees" : oerr.c_str());
            }
            if (gf) std::fclose(gf);
        }
    }
    const engine::FrameStats st = g_renderer.stats();
    float mx = 0.0f, mn = 0.0f;
    unsigned checked = 0;
    g_renderer.check_against_field(mx, mn, checked);
    if (debug_layer) {
        g_renderer.drain_debug_messages("build/d3d12_validation.txt");
        g_renderer.dump_draw_args("build/draw_args.txt");
    }

    if (std::string(cmdline ? cmdline : "").find("--slot-report") != std::string::npos) {
        g_renderer.slot_report((shot_path + ".slots.txt").c_str());
    }

    // --pick px py [px py ...]: what is AT a pixel. Marches the CPU
    // field along that pixel's ray and reports the hit, how far the 3D
    // terms moved the surface off the 2.5D heightfield, and how sharp the
    // field is there. The dark patches went two rounds of confident wrong
    // explanations for want of exactly this: a world position.
    const std::string cls = cmdline ? cmdline : "";
    const size_t pk = cls.find("--pick");
    if (pk != std::string::npos) {
        const std::string pp = shot_path + ".pick.txt";
        FILE* pf = std::fopen(pp.c_str(), "w");
        const engine::SeedGround& wg = g_world.ground();
        float fwd[3], right[3], up[3];
        g_camera.basis(fwd, right, up);
        const char* s = cls.c_str() + pk + 6;
        float px = 0.0f, py = 0.0f;
        int used = 0;
        while (pf && std::sscanf(s, "%f %f%n", &px, &py, &used) == 2) {
            s += used;
            const float nx = ((px + 0.5f) / g_res_w) * 2.0f - 1.0f;
            const float ny = 1.0f - ((py + 0.5f) / g_res_h) * 2.0f;
            float d[3];
            for (int k = 0; k < 3; ++k) {
                d[k] = fwd[k] + right[k] * nx * v.tan_half_fov * v.aspect +
                       up[k] * ny * v.tan_half_fov;
            }
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (int k = 0; k < 3; ++k) d[k] /= dl;
            float t0 = 0.0f, t1 = -1.0f;
            for (float t = 0.0f; t < 12000.0f; t += (t < 200.0f ? 0.1f : 2.0f)) {
                if (wg.density(g_camera.x + d[0] * t, g_camera.y + d[1] * t,
                               g_camera.z + d[2] * t) > 0.0f) { t1 = t; break; }
                t0 = t;
            }
            std::fprintf(pf, "pixel (%.0f, %.0f): ", px, py);
            if (t1 < 0.0f) { std::fprintf(pf, "no hit within 2 km\n"); continue; }
            for (int it = 0; it < 30; ++it) {
                const float tm = 0.5f * (t0 + t1);
                if (wg.density(g_camera.x + d[0] * tm, g_camera.y + d[1] * tm,
                               g_camera.z + d[2] * tm) > 0.0f) t1 = tm; else t0 = tm;
            }
            const float hx = g_camera.x + d[0] * t1, hy = g_camera.y + d[1] * t1,
                        hz = g_camera.z + d[2] * t1;
            const float e = 0.05f;
            float g[3] = {
                wg.density(hx + e, hy, hz) - wg.density(hx - e, hy, hz),
                wg.density(hx, hy + e, hz) - wg.density(hx, hy - e, hz),
                wg.density(hx, hy, hz + e) - wg.density(hx, hy, hz - e)};
            const float gl = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
            // Outward normal points toward air, which is -grad(density).
            const float n[3] = {-g[0] / gl, -g[1] / gl, -g[2] / gl};
            const float h = wg.height(hx, hz);
            // The 3D terms' contribution here: density minus the
            // heightfield's own (h - y). Near the surface that is the
            // overhang displacement; caves are masked off near grade.
            const float term = wg.density(hx, hy, hz) - (h - hy);
            // Crease sharpness: the largest second difference of that term
            // over a 0.5 m step, in metres. A smooth field gives a few
            // centimetres; a knife edge gives metres.
            float crease = 0.0f;
            const float st = 0.5f;
            const float c0 = term;
            for (int ax = 0; ax < 3; ++ax) {
                float o[3] = {0, 0, 0};
                o[ax] = st;
                const float tp = wg.density(hx + o[0], hy + o[1], hz + o[2]) -
                                 (wg.height(hx + o[0], hz + o[2]) - (hy + o[1]));
                const float tm2 = wg.density(hx - o[0], hy - o[1], hz - o[2]) -
                                  (wg.height(hx - o[0], hz - o[2]) - (hy - o[1]));
                const float c = std::fabs(tp - 2.0f * c0 + tm2);
                if (c > crease) crease = c;
            }
            // Which LOD ring owns the hit: the finest level whose 7x7
            // columns around the camera's chunk reach it.
            int lod = -1;
            for (int L = 0; L < engine::kLodCount; ++L) {
                const float S = engine::lod_chunk_size(L);
                const int cx = int(std::floor(g_camera.x / S)), cz = int(std::floor(g_camera.z / S));
                const int hxk = int(std::floor(hx / S)), hzk = int(std::floor(hz / S));
                if (std::abs(hxk - cx) <= engine::kRingHalf &&
                    std::abs(hzk - cz) <= engine::kRingHalf) { lod = L; break; }
            }
            const float S = lod >= 0 ? engine::lod_chunk_size(lod) : 0.0f;
            float edge = 0.0f;
            if (S > 0.0f) {
                const float fx = hx / S - std::floor(hx / S), fz = hz / S - std::floor(hz / S);
                const float ex = (fx < 1.0f - fx ? fx : 1.0f - fx) * S;
                const float ez = (fz < 1.0f - fz ? fz : 1.0f - fz) * S;
                edge = ex < ez ? ex : ez;
            }
            std::fprintf(pf, "hit (%.2f, %.2f, %.2f) at %.1f m\n", hx, hy, hz, t1);
            std::fprintf(pf, "  normal (%.2f, %.2f, %.2f) -- %s\n", n[0], n[1], n[2],
                         n[1] < 0.0f ? "FACES DOWN" : (n[1] < 0.3f ? "near vertical" : "faces up"));
            std::fprintf(pf, "  heightfield y %.2f, so the 3D terms moved the surface %+.2f m\n",
                         h, hy - h);
            std::fprintf(pf, "  3D term at the hit %+.2f m; crease (2nd diff over 0.5 m) %.3f m\n",
                         term, crease);
            std::fprintf(pf, "  ring LOD %d (voxel %.1f m), %.2f m from a chunk edge\n",
                         lod, lod >= 0 ? engine::lod_voxel(lod) : 0.0f, edge);
            // What is actually resident around the hit, per LOD: the hit's
            // column and its four neighbours, at the hit's y-level and one
            // either side. G = holds geometry, e = resident but meshed
            // empty, . = not resident.
            for (int L = 0; L < engine::kLodCount; ++L) {
                const float S = engine::lod_chunk_size(L);
                const int cx = int(std::floor(hx / S)), cy = int(std::floor(hy / S));
                const int cz = int(std::floor(hz / S));
                const int off[5][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1}};
                bool any = false;
                std::string row;
                for (int c = 0; c < 5; ++c) {
                    row += c == 0 ? " here[" : (c == 1 ? " -x[" : c == 2 ? " +x[" : c == 3 ? " -z[" : " +z[");
                    for (int dy = -1; dy <= 1; ++dy) {
                        engine::ChunkKey k;
                        k.x = cx + off[c][0]; k.y = cy + dy; k.z = cz + off[c][1]; k.lod = L;
                        UINT sl = 0;
                        const bool res = g_renderer.streamer().slot_of(k, sl);
                        row += !res ? '.' : (sl == engine::kNoSlot ? 'e' : 'G');
                        if (res) any = true;
                    }
                    row += "]";
                }
                if (any) std::fprintf(pf, "    LOD %d chunk (%d,%d,%d), y-levels below/at/above:%s\n",
                                      L, cx, cy, cz, row.c_str());
            }

            // The region-cell blend either side of the hit, half a metre
            // each way along the surface normal's horizontal part. The
            // field blends biome properties over the 4 NEAREST cells only;
            // if a 5th would still have had weight, the blend jumps where
            // the 4th and 5th trade places -- a straight bisector.
            const worldgen::SeedWorld& sw = wg.world();
            const worldgen::WorldParams& wp = wg.params();
            const float hl = std::sqrt(n[0] * n[0] + n[2] * n[2]);
            {
                // A STEP is a change that does not shrink with the
                // distance: compare 2 mm across against 2 cm across.
                const float ux = hl > 1e-4f ? n[0] / hl : 1.0f;
                const float uz = hl > 1e-4f ? n[2] / hl : 0.0f;
                float jh[2], jt[2];
                const float arms[2] = {0.001f, 0.01f};
                for (int a = 0; a < 2; ++a) {
                    const float r = arms[a];
                    const float ax = hx - ux * r, az = hz - uz * r;
                    const float bx = hx + ux * r, bz = hz + uz * r;
                    jh[a] = wg.height(bx, bz) - wg.height(ax, az);
                    jt[a] = (wg.density(bx, hy, bz) - (wg.height(bx, bz) - hy)) -
                            (wg.density(ax, hy, az) - (wg.height(ax, az) - hy));
                }
                std::fprintf(pf, "  across the line: heightfield %+.4f m over 2 mm, %+.4f m over"
                                 " 2 cm; 3D term %+.4f over 2 mm, %+.4f over 2 cm\n",
                             jh[0], jh[1], jt[0], jt[1]);
            }
            for (int side = -1; side <= 1; side += 2) {
                const float qx = hx + (hl > 1e-4f ? n[0] / hl : 1.0f) * 0.5f * float(side);
                const float qz = hz + (hl > 1e-4f ? n[2] / hl : 0.0f) * 0.5f * float(side);
                const float wx = qx + wp.warp_amp * ::fbm(qx * wp.warp_freq,
                                     qz * wp.warp_freq, 2, 2.0f, 0.5f, sw.s_wx);
                const float wz = qz + wp.warp_amp * ::fbm(qx * wp.warp_freq,
                                     qz * wp.warp_freq, 2, 2.0f, 0.5f, sw.s_wz);
                std::vector<std::pair<float, int> > all;
                for (size_t c = 0; c < sw.pts.size(); ++c) {
                    const float ddx = sw.pts[c].first - wx, ddz = sw.pts[c].second - wz;
                    all.push_back(std::make_pair(std::sqrt(ddx * ddx + ddz * ddz), int(c)));
                }
                std::partial_sort(all.begin(), all.begin() + 6, all.end());
                std::fprintf(pf, "  %s side: heightfield %.2f m, nearest cells (dist-d0 m, "
                                 "biome, overhang, weight):",
                             side < 0 ? "-" : "+", wg.height(qx, qz));
                for (int k = 0; k < 6; ++k) {
                    const int b = sw.biome[all[k].second];
                    const float t = 1.0f - (all[k].first - all[0].first) / wp.blend_width;
                    const float wt = t > 0.0f ? t * t : 0.0f;
                    std::fprintf(pf, " %s[%.0f b%d %.2f w%.3f]", k == 4 ? "| " : "",
                                 all[k].first - all[0].first, b,
                                 b >= 0 ? wg.table()[b].overhang_strength : -1.0f, wt);
                }
                std::fprintf(pf, "\n");
            }
        }
        if (pf) std::fclose(pf);
    }

    if (g_ui.ready()) {
        g_renderer.flush();
        g_renderer.set_overlay(nullptr);
        g_ui.shutdown();
    }
    g_map_draw.shutdown();
    g_renderer.shutdown();
    g_physics.shutdown();

    const std::string sp = shot_path + ".txt";
    if (FILE* f = std::fopen(sp.c_str(), "w")) {
        std::fprintf(f, "resident chunks %zu\npending %zu\nfree slots %zu\n",
                     st.resident, st.pending, st.free_slots);
        std::fprintf(f, "vertices %u\nindices %u\ntriangles %u\nslots overflowed %u\n",
                     st.vertices, st.indices, st.indices / 3, st.overflowed);
        write_rock_report(f, g_camera.x, g_camera.z, false);
        write_mushroom_report(f, g_camera.x, g_camera.y, g_camera.z);
        write_particle_light_report(f, g_camera.x, g_camera.y, g_camera.z);
        {
            // Layer C: what the density field came to HERE, which is
            // the whole of an ambient field's state (decision 5).
            const engine::AmbientField& af = g_renderer.ambient_field();
            if (af.any()) {
                std::fprintf(f, "ambient fields: %u motes drawn\n", af.live());
                for (size_t i = 0; i < af.states().size(); ++i)
                    std::fprintf(f, "  %-12s density %.3f -> %u motes\n",
                                 af.states()[i].id.c_str(), af.states()[i].density,
                                 af.states()[i].live);
            }
        }
        // THE SURFACE CACHE (docs/adr-012 phase 0), whether or not
        // anything is within reach of the camera: the allocation is
        // about what is BUILT, and `overflow` is the one number that
        // must never be read past in silence -- a piece with no tile
        // is drawn with the open-ground answer, which is a lighting
        // fault that reads as a shading one.
        {
            // WHAT THE BUILD LAYER DREW, and what it could not. A piece
            // out of the frustum is a CASTER, so an instance that falls
            // off the end of kMaxDrawn is an occluder that is not in any
            // cascade or light face -- sun through a wall, which no guard
            // that reads a surface can see. It used to truncate with a
            // bare continue and say nothing.
            const engine::build::BuildRenderer& br = g_renderer.builds();
            if (br.instances() > 0 || br.dropped() > 0)
                std::fprintf(f, "build draw: %zu pieces placed, %zu instances "
                                "(%zu in the frustum, %zu casters out of it) of %u, "
                                "%zu IN RANGE WITH NO ROOM\n",
                             g_structures.pieces().size(), br.instances(), br.drawn(),
                             br.instances() - br.drawn(),
                             engine::build::BuildRenderer::kMaxDrawn, br.dropped());
            // What a building leaves the player's BODY (light_bodies):
            // a body has no lightmap, so this is all that dims it indoors.
            if (g_renderer.build_boxes() > 0) {
                const float* e = g_renderer.player_room_emit();
                std::fprintf(f, "body room: keeps %.3f of the sky and bounce, lamps %.3f %.3f %.3f lux, "
                                "the eye's air %.3f; %.3f ms of CPU\n",
                             double(g_renderer.player_room_open()), double(e[0]), double(e[1]),
                             double(e[2]), double(g_renderer.build_cam_enclosure()),
                             double(g_renderer.body_room_ms()));
            }
        }
        {
            const engine::build::BuildLightmap& lm = g_renderer.build_lightmap();
            if (lm.allocated() > 0 || lm.overflow() > 0) {
                std::fprintf(f, "build lightmap: %zu tiles, %zu bands, %u of %u rows, "
                                "%.1f MB, %zu with no room; %zu traced, %zu waiting; "
                                "fill %.3f%s\n",
                             lm.allocated(), lm.bands(), lm.rows_used(),
                             engine::build::BuildLightmap::kH,
                             double(lm.bytes()) / 1048576.0, lm.overflow(),
                             lm.traced(), lm.dirty(), double(lm.fill()),
                             !g_renderer.build_lightmap_on() ? " (NOT READ)"
                                 : (lm.tracing() ? "" : " (NOT TRACED)"));
                // THE TREE EVERY RAY GOES THROUGH. It was a per-piece
                // gather of the 512 nearest boxes, and on a 4,000-piece
                // build that capped 15,984 traces out of 16,000 -- so
                // what this line says now is the whole box list and
                // whether anything at all was left out of it.
                const engine::build::BuildBvh& bvh = g_structures.gi_bvh();
                if (!bvh.boxes().empty())
                    std::fprintf(f, "build GI tree: %zu boxes, %zu nodes (%zu leaves, depth "
                                    "%d), %.2f ms to build, %.2f MB, %zu with no room%s; "
                                    "%zu GPU uploads\n",
                                 bvh.boxes().size(), bvh.nodes().size(), bvh.leaves(),
                                 bvh.depth(), bvh.last_build_ms(),
                                 double(bvh.bytes()) / 1048576.0, bvh.overflow(),
                                 bvh.overflow() ? " (CAPPED)" : "", lm.uploads());
            }
        }
        if (g_renderer.build_boxes_total() > 0) {
            // The building's own half of the lighting. The TOTAL matters
            // as much as the count: a piece past BG_BOXES is not in the
            // field at all, which reads as light through a wall standing
            // in front of you, and a silent cap in this layer has now
            // been wrong three times out of three (ADR-010 decision 12).
            const float ep[3] = {g_camera.x, g_camera.y, g_camera.z};
            float elux[3] = {0, 0, 0};
            g_renderer.build_emit_at(ep, elux);
            std::fprintf(f, "build GI: %zu boxes within %.0f m of the eye, of %zu in the "
                            "tree%s; enclosure at the eye "
                            "%.3f; %zu emitters, putting %.3g lux at the eye\n",
                         g_renderer.build_boxes(),
                         double(engine::BuildField::kGather),
                         g_structures.gi_bvh().boxes().size(),
                         g_renderer.build_capped() ? " (CAPPED)" : "",
                         double(g_renderer.build_cam_enclosure()), g_renderer.build_emitters(),
                         double(elux[0] + elux[1] + elux[2]) / 3.0);
        }
        {
            // The flames near the eye: how hard the wind reaches each
            // (the draught, after the shelter of the walls round it) and
            // where its wander has taken it at the still's own clock --
            // what moves its shadows (local_lights.hlsli's march).
            int shown = 0;
            for (const engine::LocalLight& L : g_renderer.lights()) {
                if (L.flicker <= 0.0f || shown >= 4) continue;
                const float dx = L.pos[0] - g_camera.x, dz = L.pos[2] - g_camera.z;
                if (dx * dx + dz * dz > 60.0f * 60.0f) continue;
                float wob[3];
                const float dr = g_renderer.flame_offset(L, still_t, wob);
                const float lat = std::sqrt(wob[0] * wob[0] + wob[2] * wob[2]);
                // The wall along each axis, as flame_shelter sees it.
                char walls[96] = "";
                {
                    static const char* kName[4] = {"+x", "-x", "+z", "-z"};
                    float wd[4];
                    g_renderer.flame_walls(L.pos, wd);
                    int at = 0;
                    for (int k = 0; k < 4; ++k)
                        at += std::snprintf(walls + at, sizeof walls - size_t(at), wd[k] >= 0.0f ? " %s %.1f m" : " %s none",
                                            kName[k], double(wd[k]));
                }
                std::fprintf(f, "flame %u at (%.1f, %.1f, %.1f): %.0f lm, shelter %.2f (walls within 5 m:%s), "
                                "draught %.2fx, wandered (%.3f, %.3f, %.3f) m, %.0f cm across the ground\n",
                             L.id, double(L.pos[0]), double(L.pos[1]), double(L.pos[2]),
                             double(L.lumens), double(g_renderer.flame_shelter(L.id, L.pos)), walls,
                             double(dr), double(wob[0]), double(wob[1]), double(wob[2]),
                             double(lat * 100.0f));
                ++shown;
            }
        }
        {
            // The cascades as configured, and what a texel of each
            // covers: the near one against the sun's own penumbra
            // (0.0093 x the caster's height) is what says whether more
            // resolution can still buy anything.
            // The render size (ADR-024 phase 2): what the scene was drawn
            // at, and the window it was upscaled to.
            std::fprintf(f, "render: %u x %u of the window's %u x %u (scale %.3f)%s; upscaler %s%s%s\n",
                         g_renderer.render_width(), g_renderer.render_height(), g_renderer.width(),
                         g_renderer.height(), g_renderer.render_scale(),
                         g_renderer.upscaling() ? ", upscaled" : "", g_renderer.last_upscaler().c_str(),
                         g_renderer.upscaler() == 1 && !g_renderer.last_frame_fsr() ? " -- FSR asked for and NOT running: " : "",
                         g_renderer.upscaler() == 1 && !g_renderer.last_frame_fsr() ? g_renderer.upscaler_note().c_str() : "");
            if (g_renderer.upscaler() == 1)
                std::fprintf(f, "  FSR versions this card is offered: %s\n", g_renderer.fsr_available().c_str());
            if (g_renderer.upscaler() == 1 && !g_renderer.last_frame_fsr()) {
                bool l = false, c = false, fl = false;
                g_renderer.fsr_state(l, c, fl);
                std::fprintf(f, "  FSR: loader %s, context %s, dispatch %s\n", l ? "loaded" : "NOT loaded",
                             c ? "made" : "NOT made", fl ? "FAILED" : "not failed");
            }
            static const char* kShadowQ[5] = {"low", "medium", "high", "very high", "ultra"};
            const int sq = int(g_renderer.shadow_quality() + 0.5f);
            std::fprintf(f, "shadows: %s, atlas %u^2 x %u (%.0f MB); cascade res/texel",
                         kShadowQ[sq < 0 ? 0 : (sq > 4 ? 4 : sq)], g_renderer.shadow_atlas_res(),
                         engine::Renderer::cascade_count(),
                         double(g_renderer.shadow_bytes()) / (1024.0 * 1024.0));
            for (UINT c = 0; c < engine::Renderer::cascade_count(); ++c)
                std::fprintf(f, " %u/%.1fcm", g_renderer.cascade_res(c),
                             100.0 * double(g_renderer.cascade_texel(c)));
            // Cascade 0's far edge is the level's too, and the texels
            // above cannot be read without it.
            std::fprintf(f, "; cascade 0 to %.0f m\n", double(g_renderer.cascade_split0()));
            {
                static const char* kCloudQ[3] = {"quarter", "half", "full"};
                const engine::Clouds& cl = g_renderer.cloud_layer();
                std::fprintf(f, "clouds: %s resolution, %u x %u, %.0f MB\n", kCloudQ[cl.quality()], cl.march_width(),
                             cl.march_height(), double(cl.target_bytes()) / (1024.0 * 1024.0));
            }
            const engine::Renderer::CrackCount& cc = g_renderer.last_cracks();
            std::fprintf(f, "cracks below the horizon: %zu undrawn (far depth, scene targets clear); "
                            "far depth alone %zu; of %zu pixels below it\n",
                         cc.undrawn, cc.by_depth, cc.below_horizon);
            if (!cc.where.empty()) {
                std::fprintf(f, "undrawn pixels (x y):");
                for (size_t q = 0; q < cc.where.size(); ++q)
                    std::fprintf(f, " %d %d", cc.where[q].first, cc.where[q].second);
                std::fprintf(f, "\n");
            }
        }
        {
            // The atmosphere (ADR-004 L2): the hour, the light, and the
            // GPU's sky table against the CPU's march of it.
            const engine::SkyFrame& sf = g_renderer.sky_frame();
            const float kl = 0.2126f * sf.key_lux[0] + 0.7152f * sf.key_lux[1] + 0.0722f * sf.key_lux[2];
            const float sm = 3.14159265f * (0.2126f * sf.sky_mean[0] + 0.7152f * sf.sky_mean[1] + 0.0722f * sf.sky_mean[2]);
            std::fprintf(f, "sky: %02d:%02d, sun %.1f deg up; key light the %s, %.4g lux; sky on level ground %.4g lux\n",
                         int(sf.hours), int((sf.hours - float(int(sf.hours))) * 60.0f), sf.sun_elevation_deg,
                         sf.key_is_moon ? "moon" : "sun", kl, sm);
            {
                // The weather (weather.h) and the sea under the camera.
                const engine::WeatherState& w = g_world.weather_state();
                const WwSea& sea = g_world.sea();
                double m0 = 0.0;
                for (int i = 0; i < WW_WAVES; ++i) m0 += 0.5 * double(sea.amp[i]) * sea.amp[i];
                const float sl = g_world.ground().params().sea_level;
                const float depth = sl - g_world.ground().height(g_camera.x, g_camera.z);
                std::fprintf(f, "weather: %s, storm %.2f, wind %.1f m/s towards (%.2f, %.2f), gusts %.2f; "
                                "sea developed for %.1f m/s, swell Hs %.2f m towards (%.2f, %.2f); "
                                "deep-water Hs %.2f m; camera (%.1f, %.1f, %.1f) over %.1f m of water, significant height there %.2f m\n",
                             g_world.weather().automatic() ? "automatic" : "fixed", w.storm, w.wind_speed,
                             w.wind_dir[0], w.wind_dir[1], w.gust, w.sea_wind, w.swell_hs, w.swell_dir[0],
                             w.swell_dir[1], 4.0 * std::sqrt(m0), g_camera.x, g_camera.y, g_camera.z, depth,
                             depth > 0.0f ? ww_significant_height_lod(sea, depth, 0.0f) : 0.0f);
                // ADR-006 stage 2: which side of the water the still was
                // taken from decides everything in it.
                if (g_renderer.camera_underwater())
                    std::fprintf(f, "underwater: the eye is %.2f m under the surface (post.hlsl cs_underwater)\n",
                                 g_renderer.camera_water_depth());
                else
                    std::fprintf(f, "underwater: no\n");
                {
                    const engine::Strike& st = g_renderer.strike();
                    if (st.active)
                        std::fprintf(f, "  lightning: %s strike %.0f m away at (%.0f, %.0f), %.0f ms in, %.3g cd now, "
                                        "channel %.2f; thunder %.1f s after the flash\n",
                                     st.ground ? "ground" : "in-cloud", st.distance, st.ground_pt[0], st.ground_pt[2],
                                     st.age * 1000.0f, st.candela, st.channel, st.distance / 343.0f);
                    else
                        std::fprintf(f, "  lightning: none this frame\n");
                }
                {
                    // The exploration fog's visibility (haze.hlsli), from
                    // its own layers alone (the froxel mist's patches add
                    // to it near the ground): the 2% contrast distance,
                    // 3.912 / sigma, along a level line at a few heights.
                    const float sl = g_world.ground().params().sea_level;
                    auto vis = [&](float y) {
                        const float s = g_renderer.height_fog_sigma(y);
                        return s > 0.0f ? 3.912f / s : 0.0f;
                    };
                    if (!g_renderer.height_fog())
                        std::fprintf(f, "  height fog: off (--no-height-fog, or the tuning panel's Fog group)\n");
                    else
                    std::fprintf(f, "  height fog: valley %.2f, low sun x%.2f; level visibility at the eye (%.0f m) %.0f m, at 20 m "
                                    "%.0f m, at 300 m %.0f m, at 600 m %.0f m\n",
                                 g_renderer.height_fog_valley(), g_renderer.height_fog_low_sun(), g_camera.y - sl, vis(g_camera.y), vis(sl + 20.0f),
                                 vis(sl + 300.0f), vis(sl + 600.0f));
                }
                float wet_now = 0.0f, puddle_now = 0.0f;
                g_renderer.wetness(wet_now, puddle_now);
                std::fprintf(f, "  rain: %.2f (%s), cloud cover %.2f; ground wetness %.2f, puddles %.2f\n",
                             g_renderer.rain_intensity(),
                             !g_renderer.rain_on() ? "off" : "from the clouds unless --rain",
                             g_renderer.cloud_layer().coverage(), wet_now, puddle_now);
                {
                    const engine::OceanDetail& od = g_renderer.ocean();
                    std::fprintf(f, "  sea slope (mean square, both axes): Cox-Munk %.4f; trains %.4f, ripples %.4f "
                                    "(31 m tile %.4f, 7.7 m tile %.4f)%s\n",
                                 od_cox_munk(w.sea_wind > 1.0f ? w.sea_wind : 1.0f),
                                 od.gerstner_variance(), od.variance(0) + od.variance(1), od.variance(0), od.variance(1),
                                 g_renderer.wave_detail() ? "" : " -- ripples OFF");
                }
                // Along the view, flat: what the water ahead can carry.
                const float fx = std::sin(g_camera.yaw), fz = std::cos(g_camera.yaw);
                std::fprintf(f, "  ahead (depth m / Hs m):");
                const float ahead[5] = {25.0f, 50.0f, 100.0f, 200.0f, 400.0f};
                for (float a : ahead) {
                    const float px = g_camera.x + fx * a, pz = g_camera.z + fz * a;
                    const float d = sl - g_world.ground().height(px, pz);
                    std::fprintf(f, " %.0f m: %.1f / %.2f;", a, d,
                                 d > 0.0f ? ww_significant_height_lod(sea, d, 0.0f) : 0.0f);
                }
                std::fprintf(f, "\n");
            }
            const engine::Renderer::PostTimes& pt = g_renderer.post_times();
            std::fprintf(f, "gpu: atmosphere %.3f ms, mist inject %.3f ms, mist integrate %.3f ms, "
                            "post chain in all %.3f ms (smoothed over the still's frames)\n",
                         pt.atmosphere, pt.mist_inject, pt.mist_integrate, pt.post_total);
            const engine::Renderer::CloudShadowReport& csr = g_renderer.last_cloud_shadow();
            if (csr.valid)
                std::fprintf(f, "cloud shadow: %.1f%% of its 12 x 12 km sunlit (beam T > 0.5), mean T %.3f; "
                                "percentiles 10/25/50/75/90: %.3f %.3f %.3f %.3f %.3f\n",
                             csr.sunlit * 100.0f, csr.mean_t, csr.pct[0], csr.pct[1], csr.pct[2], csr.pct[3], csr.pct[4]);
            const engine::Renderer::SkyCheck& sk = g_renderer.last_sky_check();
            if (sk.valid)
                std::fprintf(f, "sky table GPU vs CPU: %d texels, mean %.3f%%, worst %.3f%% at (%.0f, %.0f)\n",
                             sk.texels, sk.mean_rel * 100.0f, sk.worst_rel * 100.0f, sk.worst_at[0], sk.worst_at[1]);
        }
        {
            // The exposure meter (ADR-004 L1): what it saw and what it
            // chose. The histogram is of log2 luminance in nits, every
            // second pixel each way, of what TAA produced.
            const engine::Renderer::ExposureReport& er = g_renderer.last_exposure();
            if (er.valid) {
                std::fprintf(f, "exposure: EV100 %.2f (metered mean %.0f nits, this frame's target %.0f), "
                                "x%.3g, compensation %+.1f stops, tonemap %s\n",
                             er.ev100, std::exp2(er.adapted_log2), std::exp2(er.target_log2), er.exposure,
                             g_renderer.ev_comp(),
                             g_renderer.tonemap() == 1u ? "AgX" : g_renderer.tonemap() == 2u ? "ACES" : "raw");
                std::fprintf(f, "dark vision: light presence %.2f (%.3g lux on the ground under the eye, from the lights and the emissive pieces in clear view); "
                                "the open sky's own exposure EV100 %.2f, the eye enclosed %.3f, so indoors it is "
                                "held at EV100 %.2f (%.2g stops under)\n",
                             g_renderer.light_presence(), g_renderer.light_lux_at_eye(),
                             g_renderer.outdoor_ev100(), g_renderer.build_cam_enclosure(),
                             g_renderer.outdoor_ev100() - g_renderer.dark_vision().indoor_stops,
                             g_renderer.dark_vision().indoor_stops);
                {
                    const engine::Renderer::DepthOfField& dof = g_renderer.depth_of_field();
                    if (dof.on)
                        std::fprintf(f, "depth of field: on, focus %.1f m (target %.1f, %.0f of 64 samples past "
                                        "the player), focus held to %.0f-%.0f m, strength %.2f, blur capped at "
                                        "%.1f%% of the height%s\n",
                                     er.dof_focus, er.dof_target, er.dof_samples, dof.min_focus, dof.max_focus,
                                     dof.strength, dof.max_blur * 100.0f,
                                     dof.fixed_focus > 0.0f ? " (fixed focus)" : "");
                    else
                        std::fprintf(f, "depth of field: off (headless default; --dof for a still as played)\n");
                }
                std::fprintf(f, "fire by day: x%.4g on every flame, spark, ember and burning piece "
                                "(--fire-day %.2f; 1 is as bright against the scene as beside a fire at night)\n",
                             g_renderer.fire_gain(), g_renderer.fire_day());
                std::fprintf(f, "pickup cue: %s, %llu motes emitted during the still, %zu drops lying (ADR-019)\n",
                             g_pickup_cue ? "on" : "off (--no-pickup-cue)", (unsigned long long)g_cue_emitted,
                             g_world.drops().drops().size());
                std::fprintf(f, "exposure: %.0f pixels metered; 10th percentile %.3g nits, 90th %.3g nits "
                                "(%.1f stops apart)\n",
                             er.metered, er.lo_nits, er.hi_nits,
                             er.lo_nits > 0.0f ? std::log2(er.hi_nits / er.lo_nits) : 0.0f);
                // One row per stop: the share of metered pixels, as a bar.
                const float step = (er.log_max - er.log_min) / 255.0f;
                double tot = 0.0;
                for (size_t k = 0; k < er.bins.size(); ++k) tot += er.bins[k];
                for (int stop = int(er.log_min); stop < int(er.log_max); ++stop) {
                    double c = 0.0;
                    for (size_t k = 0; k < er.bins.size(); ++k) {
                        const float l = er.log_min + float(k) * step;
                        if (l >= float(stop) - 0.5f * step && l < float(stop + 1) - 0.5f * step) c += er.bins[k];
                    }
                    if (c <= 0.0) continue;
                    const double share = tot > 0.0 ? c / tot : 0.0;
                    char bar[61];
                    const int nb = int(share * 120.0 + 0.5) > 60 ? 60 : int(share * 120.0 + 0.5);
                    for (int q = 0; q < nb; ++q) bar[q] = '#';
                    bar[nb] = 0;
                    std::fprintf(f, "  %7.1f-%-8.1f nits %5.1f%% %s\n", std::exp2(float(stop)),
                                 std::exp2(float(stop + 1)), share * 100.0, bar);
                }
            }
        }
        {
            // The tree list: standing, what felling owns, and the cap the
            // renderer cuts it to (felled things go first since 2026-12-18,
            // so a cut takes far standing trees only).
            size_t ts = 0, tf = 0, tc = 0;
            g_renderer.tree_list_counts(ts, tf, tc);
            const size_t tot = ts + tf;
            std::fprintf(f, "trees: %zu standing + %zu felled (stumps, pieces, debris) in the list, cap %zu: %zu cut%s\n",
                         ts, tf, tc, tot > tc ? tot - tc : size_t(0),
                         tot > tc ? " (the farthest standing trees)" : "");
        }
        {
            // What the ground cover drew in this still.
            uint32_t fc[4] = {0, 0, 0, 0};
            std::string ferr;
            if (g_renderer.foliage_counts(fc, ferr)) {
                std::fprintf(f, "foliage: %u near blades, %u far blades, %u clump cards, "
                                "%u overflowed; %zu tiles resident\n",
                             fc[0], fc[1], fc[2], fc[3], g_renderer.foliage().tiles_resident());
            }
            // ... and the undergrowth, with where to stand to look at each kind.
            engine::Undergrowth& ug = g_renderer.undergrowth();
            std::fprintf(f, "undergrowth: %zu plants resident in %zu tiles, %zu drawn, %zu triangles, %zu broken, %.2f ms of CPU%s\n",
                         ug.resident(), ug.tiles(), ug.drawn(), ug.triangles(), ug.broken_count(), ug.cpu_ms(),
                         ug.has_cards() ? "" : "; NO CARDS (tools/textures/build_foliage.py)");
            const float eye[3] = {g_camera.x, g_camera.y, g_camera.z};
            for (int k = 0; k < ug.kind_count(); ++k) {
                engine::Undergrowth::Inst pi;
                if (ug.nearest(eye, k, pi))
                    std::fprintf(f, "  nearest %s: (%.1f, %.1f, %.1f) %.2f m tall, %.0f m away\n", ug.kind(k).name.c_str(),
                                 pi.x, pi.y, pi.z, ug.height_of(pi),
                                 std::sqrt((pi.x - eye[0]) * (pi.x - eye[0]) + (pi.z - eye[2]) * (pi.z - eye[2])));
            }
        }
        std::fprintf(f, "field residual at %u vertices of slot 0: max %.4f m, mean %.4f m\n",
                     checked, mx, mn);
        std::fclose(f);
    }
    if (!ok) {
        // NEVER A MODAL BOX ON A HEADLESS PATH -- CLAUDE.md's own rule,
        // and `--shot` is the headless path it was written for. This
        // line boxed and wrote NOTHING, so a capture that failed left
        // an exit code, no BMP and no reason anywhere: `--put campfire`
        // failing was filed as "exits 1" for a day because the only
        // copy of the error was on a dialog nobody could see.
        //
        // AND IT SAYS WHETHER THE DEVICE IS GONE, because that changes
        // what the message means entirely: a failed allocation is the
        // first call that NOTICED a removal that happened earlier in
        // the frame, not the thing that went wrong. DRED's dump names
        // the pass it really stopped on.
        // The DEVICE question is asked where the HRESULT is -- in
        // `Renderer::check_hr`, which has already written the DRED dump
        // and said so in `error` if the device had gone. Asking it a
        // second time here would be a second copy of that rule, free to
        // drift from the first; this only has to report.
        if (FILE* ef = std::fopen("build/engine_error.txt", "w")) {
            std::fprintf(ef, "capture failed:\n%s\n", error.c_str());
            std::fclose(ef);
        }
        std::fprintf(stderr, "capture failed: %s\n", error.c_str());
        if (!headless) MessageBoxA(nullptr, error.c_str(), "Capture failed", MB_OK | MB_ICONERROR);
        return 1;
    }
    // --particle-burst is a guard, so it has to be able to fail the run.
    // A report nobody reads is not a check.
    return g_particle_fail;
}

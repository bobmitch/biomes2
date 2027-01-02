#include "engine/player/items.h"
#include "worldgen/assign/json_lite.h"

#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <stdexcept>

namespace engine {
namespace player {

namespace {

void held_keys(const jsonlite::Value& v, const std::string& who, std::initializer_list<const char*> ok);
void parse_guard(const jsonlite::Value& g, const std::string& who, GuardStats& o) {
    held_keys(g, who, {"damage", "poise", "parry", "stamina"});
    if (g.has("damage")) o.damage = float(g.number("damage"));
    if (g.has("poise")) o.poise = float(g.number("poise"));
    if (g.has("parry")) o.parry = float(g.number("parry"));
    if (g.has("stamina")) o.stamina = float(g.number("stamina"));
    if (o.damage < 0.0f || o.damage > 1.0f || o.poise < 0.0f || o.poise > 1.0f || o.parry < 0.0f || o.stamina < 0.0f || o.stamina > 5.0f)
        throw std::runtime_error(who + ": damage and poise are shares, 0 to 1, parry and stamina >= 0");
}
void parse_colour(const std::string& s, float out[4]);
void parse_shield(const jsonlite::Value& v, const std::string& who, ShieldShape& o) {
    held_keys(v, who, {"guard", "radius_m", "thick_m", "wood", "rim", "boss", "move"});
    o.has = true;
    if (v.has("guard")) parse_guard(v.at("guard"), who + ".guard", o.guard);
    if (v.has("radius_m")) o.radius_m = float(v.number("radius_m"));
    if (v.has("thick_m")) o.thick_m = float(v.number("thick_m"));
    if (v.has("move")) o.move = v.string("move");
    auto colour = [&](const char* k, float c[3]) {
        if (!v.has(k)) return;
        float x[4];
        parse_colour(v.string(k), x);
        for (int i = 0; i < 3; ++i) c[i] = x[i];
    };
    colour("wood", o.wood);
    colour("rim", o.rim);
    colour("boss", o.boss);
    if (o.radius_m < 0.1f || o.radius_m > 0.6f || o.thick_m < 0.004f || o.thick_m > 0.06f)
        throw std::runtime_error(who + ": radius_m is 0.1 to 0.6 and thick_m 0.004 to 0.06");
}
// A tool's `tool` block: what it does to a creature, and when (items.h).
void parse_tool_stats(const jsonlite::Value& t, const std::string& who, ToolStats& out) {
    if (t.has("damage")) out.damage = float(t.number("damage"));
    if (t.has("creature_damage")) {
        out.creature_damage = float(t.number("creature_damage"));
        if (out.creature_damage < 0.0f) throw std::runtime_error(who + ": tool creature_damage >= 0");
    }
    if (t.has("poise")) out.poise = float(t.number("poise"));
    if (out.poise < 0.0f) throw std::runtime_error(who + ": tool poise >= 0");
    if (t.has("types")) parse_damage_mix(t.at("types"), who + ": tool types", out.types);
    if (t.has("builds")) parse_condition_row(t.at("builds"), who + ": tool builds", out.builds);
    if (t.has("guard")) parse_guard(t.at("guard"), who + ": tool guard", out.guard);
    if (t.has("reach_m")) out.reach_m = float(t.number("reach_m"));
    if (t.has("tier")) out.tier = int(t.number("tier"));
    if (t.has("arc_deg")) out.arc_deg = float(t.number("arc_deg"));
    if (t.has("arc_v_deg")) out.arc_v_deg = float(t.number("arc_v_deg"));
    if (out.arc_deg < 0.0f || out.arc_deg > 240.0f || out.arc_v_deg < 0.0f || out.arc_v_deg > 150.0f)
        throw std::runtime_error(who + ": tool arc_deg is 0 to 240 and arc_v_deg 0 to 150");
    if (out.tier < 0 || out.tier > 9) throw std::runtime_error(who + ": tool tier is 0 to 9");
    if (t.has("impact_s")) out.impact_s = float(t.number("impact_s"));
    if (t.has("recover_s")) out.recover_s = float(t.number("recover_s"));
    if (t.has("anim")) out.anim = t.string("anim");
    if (t.has("anim_s")) out.anim_s = float(t.number("anim_s"));
    if (t.has("move")) out.move = t.string("move");
    if (t.has("sneak_mult")) out.sneak_mult = float(t.number("sneak_mult"));
    if (out.sneak_mult < 1.0f || out.sneak_mult > 50.0f)
        throw std::runtime_error(who + ": tool sneak_mult is 1 to 50");
    // The skills it trains (ADR-019): checked against skills.json by the
    // caller that has both tables, since the items load first.
    if (t.has("skill")) out.skill = t.string("skill");
    if (t.has("use_skill")) out.use_skill = t.string("use_skill");
    if (out.damage < 0.0f || out.reach_m <= 0.0f)
        throw std::runtime_error(who + ": tool damage >= 0, reach_m > 0");
    if (out.impact_s < 0.0f || out.recover_s < 0.0f)
        throw std::runtime_error(who + ": tool impact_s and recover_s >= 0");
    if (t.has("free_s")) {
        out.free_s = float(t.number("free_s"));
        if (out.free_s < 0.0f || out.free_s > out.recover_s)
            throw std::runtime_error(who + ": tool free_s is 0 to recover_s");
    } else if (out.free_s > out.recover_s) out.free_s = out.recover_s;
    if (t.has("dig")) {
        const jsonlite::Value& d = t.at("dig");
        out.dig_depth_m = float(d.number("depth_m"));
        if (d.has("radius_m")) out.dig_radius_m = float(d.number("radius_m"));
        if (d.has("xp")) out.dig_xp = float(d.number("xp"));
        // The depth search walks a table of lattice offsets built once for
        // kDigDepthMax; a deeper limit would be cut short in silence.
        if (out.dig_depth_m <= 0.0f || out.dig_depth_m > kDigDepthMax)
            throw std::runtime_error(who + ": tool dig.depth_m is over 0 and at most 16");
        if (out.dig_radius_m < 0.5f || out.dig_radius_m > 3.0f)
            throw std::runtime_error(who + ": tool dig.radius_m is 0.5 to 3");
        if (out.dig_xp < 0.0f || out.dig_xp > 10.0f)
            throw std::runtime_error(who + ": tool dig.xp is 0 to 10");
        if (d.has("yield")) {
            const jsonlite::Value& y = d.at("yield");
            out.dig_item = y.string("item");   // checked against the table once it is whole
            out.dig_chance = float(y.number("chance"));
            if (y.has("below_m")) out.dig_below_m = float(y.number("below_m"));
            if (out.dig_item.empty() || out.dig_chance < 0.0f || out.dig_chance > 1.0f || out.dig_below_m < 0.0f)
                throw std::runtime_error(who + ": tool dig.yield wants an item, a chance 0 to 1 and below_m >= 0");
        }
    }
}


// "#rrggbb" or "#rrggbbaa", sRGB as typed.
void parse_colour(const std::string& s, float out[4]) {
    if (s.size() != 7 && s.size() != 9) throw std::runtime_error("colour " + s + " is not #rrggbb[aa]");
    if (s[0] != '#') throw std::runtime_error("colour " + s + " is not #rrggbb[aa]");
    for (int k = 0; k < 4; ++k) {
        if (k == 3 && s.size() == 7) { out[3] = 1.0f; break; }
        const std::string h = s.substr(size_t(1 + 2 * k), 2);
        out[k] = float(std::strtol(h.c_str(), nullptr, 16)) / 255.0f;
    }
}

IconShape parse_shape(const jsonlite::Value& v) {
    IconShape s;
    parse_colour(v.string("c"), s.col);
    if (v.has("e")) {
        const jsonlite::Array& a = v.array("e");
        if (a.size() != 4) throw std::runtime_error("icon ellipse wants [cx, cy, rx, ry]");
        s.type = IconShape::Ellipse;
        for (int k = 0; k < 4; ++k) s.a[k] = float(a[size_t(k)].num);
    } else if (v.has("r")) {
        const jsonlite::Array& a = v.array("r");
        if (a.size() != 4) throw std::runtime_error("icon rect wants [x0, y0, x1, y1]");
        s.type = IconShape::Rect;
        for (int k = 0; k < 4; ++k) s.a[k] = float(a[size_t(k)].num);
    } else if (v.has("p")) {
        const jsonlite::Array& a = v.array("p");
        if (a.size() < 6 || a.size() % 2) throw std::runtime_error("icon poly wants x, y pairs, three or more");
        s.type = IconShape::Poly;
        for (size_t k = 0; k < a.size(); ++k) s.pts.push_back(float(a[k].num));
    } else {
        throw std::runtime_error("icon shape needs e, r or p");
    }
    if (v.has("rot")) s.rot = float(v.number("rot"));
    return s;
}

// ADR-025: an item's `held` block. A closed set of keys at every level -- a
// typo would otherwise draw a tool the wrong size and nobody would be told.
// What a swing's contacts cost, by Contact; only those named are set.
void parse_contacts(const jsonlite::Value& row, const std::string& who, float out[kContacts]) {
    static const char* kMet[kContacts] = {"wood", "wood_hard", "plant", "flesh", "ore", "ore_hard", "piece", "ground"};
    for (const auto& kv : row.obj) {
        int c = 0;
        while (c < kContacts && kv.first != kMet[c]) ++c;
        if (c == kContacts) throw std::runtime_error(who + ": unknown contact '" + kv.first + "'");
        out[c] = float(row.number(kv.first));
        if (out[c] < 0.0f) throw std::runtime_error(who + "." + kv.first + " >= 0");
    }
}

void held_keys(const jsonlite::Value& v, const std::string& who, std::initializer_list<const char*> ok) {
    for (const auto& kv : v.obj) {
        if (!kv.first.empty() && kv.first[0] == '_') continue;
        bool known = false;
        for (const char* k : ok) known = known || kv.first == k;
        if (!known) throw std::runtime_error(who + ": unknown key '" + kv.first + "'");
    }
}

// A `dodge` block over what `o` already says (player.dodge, and a load's own).
void parse_dodge(const jsonlite::Value& d, const std::string& who, PlayerTuning::Dodge& o) {
    held_keys(d, who, {"jog_m", "sprint_m", "time_s", "safe_s", "stamina", "again_s", "clip", "clip_s"});
    auto dn = [&](const char* k, float& f) { if (d.has(k)) f = float(d.number(k)); };
    auto pair = [&](const char* k, float* f) {
        if (!d.has(k)) return;
        const jsonlite::Array& a = d.array(k);
        if (a.size() != 2) throw std::runtime_error(who + ": " + k + " is [from, to]");
        f[0] = float(a[0].num);
        f[1] = float(a[1].num);
    };
    dn("jog_m", o.jog_m);
    dn("sprint_m", o.sprint_m);
    dn("time_s", o.time_s);
    dn("stamina", o.stamina);
    dn("again_s", o.again_s);
    pair("safe_s", o.safe_s);
    pair("clip_s", o.clip_s);
    if (d.has("clip")) o.clip = d.string("clip");
    if (o.time_s < 0.1f || o.time_s > 3.0f || o.jog_m < 0.0f || o.sprint_m < 0.0f || o.stamina < 0.0f || o.again_s < 0.0f ||
        o.safe_s[0] < 0.0f || o.safe_s[1] < o.safe_s[0] || o.safe_s[1] > o.time_s || o.clip_s[0] < 0.0f || o.clip_s[1] <= o.clip_s[0])
        throw std::runtime_error(who + ": time_s 0.1 to 3, safe_s inside it and in order, clip_s in order, the rest >= 0");
}

void parse_held_part(const jsonlite::Value& v, const std::string& who, HeldPart& out) {
    if (v.has("material")) {
        const std::string m = v.string("material");
        out.material = -1;
        for (int k = 0; k < kHeldMaterials; ++k) if (m == held_material_name(k)) out.material = k;
        if (out.material < 0)
            throw std::runtime_error(who + ": material '" + m +
                                     "' is not wood, stone, copper, horn, leather, embers or metal");
    }
    if (v.has("colour")) {
        float c[4];
        parse_colour(v.string("colour"), c);
        for (int k = 0; k < 3; ++k) out.colour[k] = c[k];
    }
}

// How a garment is cut (engine/character/garment_shape.h): a closed set of keys.
void parse_garment(const jsonlite::Value& v, const std::string& id, GarmentShape& g) {
    const std::string who = id + ": wear.garment";
    const std::string cut = v.has("cut") ? v.string("cut") : "tunic", cloth = v.has("cloth") ? v.string("cloth") : "leather";
    if (cut == "tunic") g.cut = GarmentCut::Tunic;
    else if (cut == "trousers") g.cut = GarmentCut::Trousers;
    else if (cut == "cap") g.cut = GarmentCut::Cap;
    else if (cut == "hood") g.cut = GarmentCut::Hood;
    else if (cut == "boots") g.cut = GarmentCut::Boots;
    else if (cut == "wraps") g.cut = GarmentCut::Wraps;
    else throw std::runtime_error(who + ": cut is tunic, trousers, cap, hood, boots or wraps");
    if (cloth != "leather" && cloth != "wool") throw std::runtime_error(who + ": cloth is leather or wool");
    g.wool = cloth == "wool";
    const bool tunic = g.cut == GarmentCut::Tunic, legs = g.cut == GarmentCut::Trousers;
    held_keys(v, who, {"cut", "cloth", "bind_m", "hem_m", "sleeve_m", "ease_m", "smooth_m", "flare_m", "slit_m", "neck_m", "open_m", "fold_m", "thick_m", "quilt_m",
                       "belt_y", "belt_h", "sole_m", "colour", "cord", "belt"});
    g.has = true;
    const bool foot = g.cut == GarmentCut::Boots || g.cut == GarmentCut::Wraps;
    auto num = [&](const char* k, float& f, float lo, float hi) {
        if (!v.has(k)) return;
        f = float(v.number(k));
        if (!(f >= lo && f <= hi))
            throw std::runtime_error(who + ": " + k + " is " + std::to_string(lo) + " to " + std::to_string(hi));
    };
    if (!tunic) g.belt_y = 0.0f;
    num("bind_m", g.bind_m, 0.0f, 0.48f);
    num("hem_m", g.hem_m, tunic ? 0.66f : (legs ? 0.10f : (foot ? 0.12f : 1.38f)), tunic ? 0.92f : (legs ? 0.50f : (foot ? 0.40f : 1.78f)));
    num("sole_m", g.sole_m, 0.0f, 0.03f);
    num("sleeve_m", g.sleeve_m, 0.26f, 0.45f);
    num("ease_m", g.ease_m, 0.003f, 0.04f);
    num("smooth_m", g.smooth_m, 0.0f, 0.05f);
    num("flare_m", g.flare_m, 0.0f, 0.12f);
    num("slit_m", g.slit_m, 0.0f, 0.2f);
    num("neck_m", g.neck_m, 0.0f, 0.05f);
    num("open_m", g.open_m, 0.0f, 0.25f);
    num("fold_m", g.fold_m, 0.0f, 0.015f);
    num("thick_m", g.thick_m, 0.002f, 0.012f);
    num("quilt_m", g.quilt_m, 0.0f, 0.09f);
    num("belt_y", g.belt_y, 0.0f, 1.15f);
    num("belt_h", g.belt_h, 0.02f, 0.09f);
    auto colour = [&](const char* k, float* out) {
        if (!v.has(k)) return;
        float c[4];
        parse_colour(v.string(k), c);
        for (int i = 0; i < 3; ++i) out[i] = c[i];
    };
    colour("colour", g.colour);
    colour("cord", g.cord);
    colour("belt", g.belt);
}

void parse_held(const jsonlite::Value& v, const std::string& id, HeldShape& h) {
    const std::string who = id + ": held";
    held_keys(v, who, {"haft", "head", "wraps", "hold_anim", "hold_weight"});
    h.has = true;
    if (v.has("hold_anim")) h.hold_anim = v.string("hold_anim");
    if (v.has("hold_weight")) h.hold_weight = float(v.number("hold_weight"));
    if (h.hold_weight < 0.0f || h.hold_weight > 1.0f) throw std::runtime_error(who + ": hold_weight is 0..1");
    auto num = [&](const jsonlite::Value& o, const char* k, float& f) { if (o.has(k)) f = float(o.number(k)); };
    if (v.has("haft")) {
        const jsonlite::Value& a = v.at("haft");
        held_keys(a, who + ".haft", {"length_m", "butt_m", "radius_m", "taper", "material", "colour"});
        num(a, "length_m", h.length_m);
        num(a, "butt_m", h.butt_m);
        num(a, "radius_m", h.radius_m);
        num(a, "taper", h.taper);
        parse_held_part(a, who + ".haft", h.haft);
    }
    if (h.length_m <= 0.02f || h.length_m > 2.5f || h.butt_m < 0.0f || h.butt_m > 1.0f || h.radius_m < 0.004f ||
        h.radius_m > 0.05f || h.taper < 0.2f || h.taper > 2.0f)
        throw std::runtime_error(who + ".haft: length_m 0.02..2.5, butt_m 0..1, radius_m 0.004..0.05, taper 0.2..2");
    if (v.has("head")) {
        const jsonlite::Value& a = v.at("head");
        held_keys(a, who + ".head", {"kind", "at_m", "length_m", "width_m", "thick_m", "curve_m", "back_m",
                                     "material", "colour"});
        const std::string k = a.string("kind");
        h.head = -1;
        for (int i = kHeadNone; i <= kHeadTorch; ++i) if (k == held_head_name(i)) h.head = i;
        if (h.head < 0)
            throw std::runtime_error(who + ".head: kind '" + k +
                                     "' is not none, axe, pick, knob, point, blade, hammer or torch");
        h.at_m = h.length_m;
        num(a, "at_m", h.at_m);
        num(a, "length_m", h.head_length_m);
        num(a, "width_m", h.width_m);
        num(a, "thick_m", h.thick_m);
        num(a, "curve_m", h.curve_m);
        num(a, "back_m", h.back_m);
        parse_held_part(a, who + ".head", h.head_part);
        if (h.at_m < -h.butt_m || h.at_m > h.length_m + 0.5f || h.head_length_m <= 0.0f || h.head_length_m > 1.5f ||
            h.width_m <= 0.0f || h.width_m > 0.6f || h.thick_m <= 0.0f || h.thick_m > 0.3f || h.back_m < 0.0f ||
            h.back_m > 0.6f || std::fabs(h.curve_m) > 0.3f)
            throw std::runtime_error(who + ".head: at_m on the handle, length_m 0..1.5, width_m 0..0.6, "
                                     "thick_m 0..0.3, back_m 0..0.6, |curve_m| <= 0.3");
    }
    if (v.has("wraps")) {
        const jsonlite::Array& ws = v.array("wraps");
        for (size_t i = 0; i < ws.size(); ++i) {
            held_keys(ws[i], who + ".wraps", {"at_m", "length_m", "material", "colour"});
            HeldShape::Wrap w;
            w.part.material = kMatLeather;
            w.part.colour[0] = 0.42f; w.part.colour[1] = 0.29f; w.part.colour[2] = 0.18f;
            num(ws[i], "at_m", w.at_m);
            num(ws[i], "length_m", w.length_m);
            parse_held_part(ws[i], who + ".wraps", w.part);
            if (w.length_m <= 0.0f || w.at_m < -h.butt_m || w.at_m > h.length_m)
                throw std::runtime_error(who + ".wraps: length_m > 0, at_m on the handle");
            h.wraps.push_back(w);
        }
    }
}

void parse_bow(const jsonlite::Value& v, const std::string& id, BowStats& b) {
    const std::string who = id + ": bow";
    held_keys(v, who, {"ammo", "draw_s", "least", "stamina", "hold_stamina", "recover_s", "wear", "move", "half_m", "brace_m", "wood", "cord"});
    b.has = true;
    b.ammo = v.string("ammo");      // checked against the table once it is whole
    auto num = [&](const char* k, float& f) { if (v.has(k)) f = float(v.number(k)); };
    num("draw_s", b.draw_s);
    num("least", b.least);
    num("stamina", b.stamina);
    num("hold_stamina", b.hold_stamina);
    num("recover_s", b.recover_s);
    num("wear", b.wear);
    num("half_m", b.half_m);
    num("brace_m", b.brace_m);
    if (v.has("move")) b.move = v.string("move");
    for (int c = 0; c < 2; ++c) {
        if (!v.has(c ? "cord" : "wood")) continue;
        float x[4];
        parse_colour(v.string(c ? "cord" : "wood"), x);
        for (int k = 0; k < 3; ++k) (c ? b.cord : b.wood)[k] = x[k];
    }
    if (b.draw_s < 0.1f || b.draw_s > 5.0f || b.least < 0.0f || b.least > 1.0f || b.stamina < 0.0f || b.hold_stamina < 0.0f ||
        b.recover_s <= 0.0f || b.wear < 0.0f || b.half_m < 0.2f || b.half_m > 1.2f || b.brace_m < 0.05f || b.brace_m > 0.3f)
        throw std::runtime_error(who + ": draw_s 0.1 to 5, least 0 to 1, recover_s over 0, half_m 0.2 to 1.2, brace_m 0.05 to 0.3, the rest >= 0");
}

// An item's `throw` block (docs/adr-027), a closed set of keys as `held` is.
void parse_throw(const jsonlite::Value& v, const std::string& id, ThrowStats& t) {
    const std::string who = id + ": throw";
    held_keys(v, who, {"speed_ms", "charge_s", "loft_deg", "spin_rad_s", "damage", "poise", "stamina", "mass_kg",
                       "float_kg_m3", "friction", "bounce", "arc", "use_skill", "anim", "anim_s", "flight", "quick", "recover_s",
                       "auto_pickup", "damage_by_speed", "move", "draw_s", "release_s", "stays_s", "trail_s", "trail_m"});
    t.has = true;
    auto num = [&](const char* k, float& f) { if (v.has(k)) f = float(v.number(k)); };
    if (v.has("speed_ms")) {
        const jsonlite::Array& a = v.array("speed_ms");
        if (a.size() != 2) throw std::runtime_error(who + ": speed_ms is [weakest, hardest]");
        t.speed_min = float(a[0].num);
        t.speed_max = float(a[1].num);
    }
    num("charge_s", t.charge_s);
    num("loft_deg", t.loft_deg);
    num("spin_rad_s", t.spin);
    num("damage", t.damage);
    num("poise", t.poise);
    num("stamina", t.stamina);
    num("mass_kg", t.mass_kg);
    num("float_kg_m3", t.float_kg_m3);
    num("friction", t.friction);
    num("bounce", t.bounce);
    num("anim_s", t.anim_s);
    num("quick", t.quick);
    num("recover_s", t.recover_s);
    num("draw_s", t.draw_s);
    num("release_s", t.release_s);
    if (v.has("move")) t.move = v.string("move");
    if (t.draw_s < 0.0f || t.draw_s > 2.0f || t.release_s < 0.0f || t.release_s > 1.0f)
        throw std::runtime_error(who + ": draw_s is 0 to 2 seconds, release_s 0 to 1");
    num("stays_s", t.stays_s);
    num("trail_s", t.trail_s);
    num("trail_m", t.trail_m);
    if (t.trail_s < 0.0f || t.trail_s > 3.0f || t.trail_m <= 0.0f || t.trail_m > 0.5f)
        throw std::runtime_error(who + ": trail_s is 0 to 3 seconds, trail_m over 0 to 0.5 m");
    if (t.stays_s < 0.0f || (t.stays_s > 0.0f && (!v.has("flight") || v.string("flight") != "point" || v.has("auto_pickup"))))
        throw std::runtime_error(who + ": stays_s is seconds, for what flies point first and is not picked up");
    if (v.has("auto_pickup")) t.auto_pickup = v.boolean("auto_pickup");
    if (v.has("damage_by_speed")) t.damage_by_speed = v.boolean("damage_by_speed");
    if (v.has("flight")) {
        const std::string fl = v.string("flight");
        if (fl != "tumble" && fl != "point") throw std::runtime_error(who + ": flight is tumble or point");
        t.point = fl == "point";
    }
    if (v.has("arc")) t.arc = v.boolean("arc");
    if (v.has("use_skill")) t.use_skill = v.string("use_skill");
    if (v.has("anim")) t.anim = v.string("anim");
    if (t.speed_min <= 0.0f || t.speed_max < t.speed_min || t.speed_max > 80.0f)
        throw std::runtime_error(who + ": speed_ms is 0 < weakest <= hardest <= 80");
    if (t.quick != 0.0f && (t.quick > 1.0f || t.quick * t.speed_max < t.speed_min))
        throw std::runtime_error(who + ": quick is 0, or a share of the hardest speed no slower than the weakest");
    if (t.recover_s < 0.0f) throw std::runtime_error(who + ": recover_s >= 0");
    if (t.charge_s < 0.0f || t.loft_deg < 0.0f || t.loft_deg > 45.0f || t.damage < 0.0f || t.stamina < 0.0f)
        throw std::runtime_error(who + ": charge_s, damage and stamina >= 0, loft_deg 0..45");
    if (t.mass_kg < 0.05f || t.mass_kg > 50.0f || t.float_kg_m3 < 10.0f || t.float_kg_m3 > 20000.0f)
        throw std::runtime_error(who + ": mass_kg 0.05..50, float_kg_m3 10..20000");
    if (t.friction < 0.0f || t.friction > 1.5f || t.bounce < 0.0f || t.bounce > 1.0f)
        throw std::runtime_error(who + ": friction 0..1.5, bounce 0..1");
}

}  // namespace

const char* held_head_name(int head) {
    static const char* k[] = {"none", "axe", "pick", "knob", "point", "blade", "hammer", "torch"};
    return head >= 0 && head <= kHeadTorch ? k[head] : "";
}

const char* held_material_name(int m) {
    static const char* k[] = {"wood", "stone", "copper", "horn", "leather", "embers", "metal"};
    return m >= 0 && m < kHeldMaterials ? k[m] : "";
}

IconShape parse_icon_shape(const jsonlite::Value& v) { return parse_shape(v); }

const char* wear_slot_name(int slot) {
    switch (slot) {
        case kWearHead: return "head";
        case kWearChest: return "chest";
        case kWearLegs: return "legs";
        case kWearFeet: return "feet";
        case kWearShield: return "shield";
        default: return "";
    }
}

bool ItemTable::load(const char* path, std::string& error) {
    items_.clear();
    start.clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.has("player")) {
            const jsonlite::Value& p = root.at("player");
            auto num = [&](const char* k, float& v) { if (p.has(k)) v = float(p.number(k)); };
            PlayerTuning& t = tuning;
            num("base_health", t.base_health);
            num("base_stamina", t.base_stamina);
            num("regen_interval_s", t.regen_interval_s);
            num("regen_base", t.regen_base);
            num("stamina_regen", t.stamina_regen);
            num("stamina_regen_delay_s", t.stamina_regen_delay_s);
            num("sprint_drain", t.sprint_drain);
            num("swim_drain", t.swim_drain);
            num("jump_cost", t.jump_cost);
            num("axe_cost", t.axe_cost);
            num("punch_cost", t.punch_cost);
            if (p.has("fist")) parse_tool_stats(p.at("fist"), "player.fist", t.fist);
            num("swing_buffer_s", t.swing_buffer_s);
            num("dig_cost", t.dig_cost);
            if (p.has("dodge")) {
                parse_dodge(p.at("dodge"), "player.dodge", t.dodge);
            }
            t.loads.assign(1, PlayerTuning::Load());
            t.loads[0].dodge = t.dodge;
            if (p.has("loads")) {
                const jsonlite::Array& a = p.array("loads");
                if (a.size() < 1) throw std::runtime_error("player.loads: at least one");
                t.loads.clear();
                for (size_t i = 0; i < a.size(); ++i) {
                    PlayerTuning::Load l;
                    l.name = a[i].string("name");
                    const std::string who = "player.loads " + l.name;
                    held_keys(a[i], who, {"name", "to_kg", "speed", "regen", "dodge"});
                    const bool last = i + 1 == a.size();
                    if (a[i].has("to_kg") == last) throw std::runtime_error(who + ": every load but the last has a to_kg");
                    if (!last) l.to_kg = float(a[i].number("to_kg"));
                    if (a[i].has("speed")) l.speed = float(a[i].number("speed"));
                    if (a[i].has("regen")) l.regen = float(a[i].number("regen"));
                    l.dodge = t.dodge;
                    if (a[i].has("dodge")) parse_dodge(a[i].at("dodge"), who + " dodge", l.dodge);
                    if (l.to_kg <= (i ? t.loads.back().to_kg : 0.0f) || l.speed < 0.3f || l.speed > 1.5f || l.regen < 0.0f)
                        throw std::runtime_error(who + ": to_kg rising from over 0, speed 0.3 to 1.5, regen >= 0");
                    t.loads.push_back(l);
                }
            }
            if (p.has("hands_speed")) {
                const jsonlite::Value& h = p.at("hands_speed");
                held_keys(h, "player.hands_speed", {"one", "two"});
                if (h.has("one")) t.hands_speed[kHandsOne] = float(h.number("one"));
                if (h.has("two")) t.hands_speed[kHandsTwo] = float(h.number("two"));
                for (float v : t.hands_speed)
                    if (v < 0.3f || v > 1.0f) throw std::runtime_error("player.hands_speed: shares of a run, 0.3 to 1");
            }
            if (p.has("poise")) {
                const jsonlite::Value& d = p.at("poise");
                held_keys(d, "player.poise", {"_note", "base", "back_s", "stagger_s", "immune_s", "dodge_cut_s", "step_m", "moves"});
                PlayerTuning::PoiseTuning& o = t.poise;
                auto dn = [&](const char* k, float& f) { if (d.has(k)) f = float(d.number(k)); };
                dn("base", o.base);
                dn("back_s", o.back_s);
                dn("stagger_s", o.stagger_s);
                dn("immune_s", o.immune_s);
                dn("dodge_cut_s", o.dodge_cut_s);
                dn("step_m", o.step_m);
                if (d.has("moves")) {
                    const jsonlite::Array& a = d.array("moves");
                    if (a.size() != 2) throw std::runtime_error("player.poise: moves is [struck from ahead, from behind]");
                    o.moves[0] = a[0].str;
                    o.moves[1] = a[1].str;
                }
                if (o.base <= 0.0f || o.back_s <= 0.0f || o.stagger_s <= 0.0f || o.stagger_s > 5.0f || o.immune_s < 0.0f ||
                    o.dodge_cut_s < 0.0f || o.dodge_cut_s > o.stagger_s || o.step_m < 0.0f || o.step_m > 3.0f)
                    throw std::runtime_error("player.poise: base, back_s and stagger_s > 0, immune_s >= 0, dodge_cut_s within stagger_s, step_m 0 to 3");
            }
            if (p.has("guard")) {
                const jsonlite::Value& d = p.at("guard");
                held_keys(d, "player.guard", {"_note", "arc_deg", "parry_s", "again_s", "poise", "stamina", "wear", "move"});
                PlayerTuning::GuardTuning& o = t.guard;
                auto dn = [&](const char* k, float& f) { if (d.has(k)) f = float(d.number(k)); };
                dn("arc_deg", o.arc_deg);
                dn("parry_s", o.parry_s);
                dn("again_s", o.again_s);
                dn("poise", o.poise);
                dn("stamina", o.stamina);
                dn("wear", o.wear);
                if (d.has("move")) o.move = d.string("move");
                if (o.arc_deg < 10.0f || o.arc_deg > 360.0f || o.parry_s < 0.0f || o.parry_s > 1.0f || o.again_s < 0.0f || o.poise < 0.0f ||
                    o.stamina < 0.0f || o.wear < 0.0f)
                    throw std::runtime_error("player.guard: arc_deg 10 to 360, parry_s 0 to 1, the rest >= 0");
            }
            num("push_newtons", t.push_newtons);
            num("heave_newtons", t.heave_newtons);
            num("heave_ramp_s", t.heave_ramp_s);
            num("heave_cost", t.heave_cost);
            num("bump_transfer", t.bump_transfer);
            num("drown_damage", t.drown_damage);
            num("breath_s", t.breath_s);
            num("dive_breath_s", t.dive_breath_s);
            num("breath_refill", t.breath_refill);
            if (t.breath_s <= 0.0f || t.dive_breath_s < t.breath_s || t.breath_refill <= 0.0f)
                throw std::runtime_error("player: breath_s > 0, dive_breath_s >= breath_s, breath_refill > 0");
            num("fall_safe_m", t.fall_safe_m);
            num("fall_lethal_m", t.fall_lethal_m);
            num("fall_max_damage", t.fall_max_damage);
            float slots = float(t.food_slots);
            num("food_slots", slots);
            t.food_slots = int(slots);
            num("food_decay_power", t.food_decay_power);
            num("food_refresh_at", t.food_refresh_at);
            if (t.base_health <= 0.0f || t.base_stamina <= 0.0f || t.food_slots < 1 || t.food_slots > 6 ||
                t.regen_interval_s <= 0.0f || t.fall_lethal_m <= t.fall_safe_m)
                throw std::runtime_error("player: base_health and base_stamina > 0, 1..6 food_slots, "
                                         "regen_interval_s > 0, fall_lethal_m > fall_safe_m");
        }
        if (root.has("stealth")) {
            const jsonlite::Value& p = root.at("stealth");
            auto num = [&](const char* k, float& v) { if (p.has(k)) v = float(p.number(k)); };
            StealthTuning& s = stealth;
            num("crouch_speed", s.crouch_speed);
            num("crouch_db", s.crouch_db);
            num("walk_db", s.walk_db);
            num("jog_db", s.jog_db);
            num("sprint_db", s.sprint_db);
            num("swim_db", s.swim_db);
            num("swim_idle_db", s.swim_idle_db);
            num("wade_add_db", s.wade_add_db);
            // The spikes' levels live in game/data/audio.json now, one table
            // for what is heard by the player and by creatures. A key left
            // here would be read by nobody: refused, not ignored.
            for (const char* moved : {"jump_db", "land_db", "axe_db", "punch_db", "dig_db"})
                if (p.has(moved))
                    throw std::runtime_error(std::string("stealth: ") + moved +
                                             " is an event's db in game/data/audio.json now");
            num("land_db_per_m", s.land_db_per_m);
            num("spike_decay_db_s", s.spike_decay_db_s);
            num("vis_still", s.vis_still);
            num("vis_walk", s.vis_walk);
            num("vis_jog", s.vis_jog);
            num("vis_sprint", s.vis_sprint);
            num("vis_crouch_still", s.vis_crouch_still);
            num("vis_crouch_move", s.vis_crouch_move);
            num("vis_swim", s.vis_swim);
            num("dark_lux", s.light.dark_lux);
            num("full_lux", s.light.full_lux);
            num("light_floor", s.light.floor);
            num("grass_hide_max", s.grass_hide_max);
            num("grass_body_crouch_m", s.grass_body_crouch_m);
            num("grass_body_stand_m", s.grass_body_stand_m);
            num("grass_full", s.grass_full);
            num("grass_moving", s.grass_moving);
            num("grass_near_m", s.grass_rule.near_m);
            num("grass_full_m", s.grass_rule.full_m);
            num("grass_steep_lo", s.grass_rule.steep_lo);
            num("grass_steep_hi", s.grass_rule.steep_hi);
            if (s.grass_hide_max < 0.0f || s.grass_hide_max > 1.0f || s.grass_body_crouch_m <= 0.0f ||
                s.grass_body_stand_m <= 0.0f || s.grass_moving < 0.0f || s.grass_moving > 1.0f ||
                s.grass_rule.full_m < s.grass_rule.near_m || s.grass_rule.steep_hi < s.grass_rule.steep_lo)
                throw std::runtime_error("stealth: grass_hide_max and grass_moving in [0, 1], bodies > 0, "
                                         "grass_near_m <= grass_full_m, grass_steep_lo <= grass_steep_hi");
            if (s.crouch_speed <= 0.0f || s.spike_decay_db_s <= 0.0f || s.light.dark_lux <= 0.0f ||
                s.light.full_lux <= s.light.dark_lux)
                throw std::runtime_error("stealth: crouch_speed and spike_decay_db_s > 0, 0 < dark_lux < full_lux");
        }
        if (root.has("logs")) {
            const jsonlite::Value& p = root.at("logs");
            auto num = [&](const char* k, float& v) { if (p.has(k)) v = float(p.number(k)); };
            LogTuning& g = logs;
            num("wood_density", g.wood_density);
            num("chop_damage", g.chop_damage);
            num("health_per_m3", g.health_per_m3);
            num("min_health", g.min_health);
            num("split_at", g.split_at);
            float billets = float(g.billets);
            num("billets", billets);
            g.billets = int(billets + 0.5f);
            if (p.has("wood_item")) g.wood_item = p.string("wood_item");
            num("wood_per_m3", g.wood_per_m3);
            num("billet_max_m", g.billet_max_m);
            num("shed_after_s", g.shed_after_s);
            num("crown_mass_share", g.crown_mass_share);
            num("topple_spin_rad_s", g.topple_spin_rad_s);
            num("knock_spin_rad_s", g.knock_spin_rad_s);
            num("hinge_release_deg", g.hinge_release_deg);
            num("debris_toss", g.debris_toss);
            num("impact_per_chop", g.impact_per_chop);
            num("impact_min_speed", g.impact_min_speed);
            num("impact_lean_deg", g.impact_lean_deg);
            num("impact_keep", g.impact_keep);
            float debris = float(g.debris_pieces);
            num("debris_pieces", debris);
            g.debris_pieces = int(debris + 0.5f);
            num("debris_rest_s", g.debris_rest_s);
            num("debris_fade_s", g.debris_fade_s);
            if (g.chop_damage <= 0.0f || g.health_per_m3 <= 0.0f || g.min_health <= 0.0f ||
                g.split_at <= 0.05f || g.split_at >= 0.95f || g.billets < 1 || g.billets > 8 ||
                g.impact_per_chop <= 0.0f || g.debris_pieces < 0 || g.debris_pieces > 8 ||
                g.billet_max_m <= 0.1f || g.debris_fade_s <= 0.0f ||
                g.crown_mass_share < 0.0f || g.crown_mass_share > 0.5f)
                throw std::runtime_error("logs: chop_damage, health_per_m3, min_health, "
                                         "impact_per_chop and debris_fade_s > 0, 0.05 < split_at < 0.95, "
                                         "1..8 billets, 0..8 debris_pieces, crown_mass_share 0..0.5");
        }
        if (root.has("drops")) {
            const jsonlite::Value& p = root.at("drops");
            auto num = [&](const char* k, float& v) { if (p.has(k)) v = float(p.number(k)); };
            DropTuning& d = drops;
            num("merge_m", d.merge_m);
            num("despawn_days", d.despawn_days);
            num("size", d.size);
            num("fade_s", d.fade_s);
            num("pop_up_ms", d.pop_up_ms);
            num("pop_out_ms", d.pop_out_ms);
            num("pop_spin", d.pop_spin);
            num("settle_speed", d.settle_speed);
            num("settle_s", d.settle_s);
            num("air_max_s", d.air_max_s);
            num("catch_grace_s", d.catch_grace_s);
            num("pull_s", d.pull_s);
            num("pull_s_per_m", d.pull_s_per_m);
            num("pull_max_s", d.pull_max_s);
            num("pull_lift_m", d.pull_lift_m);
            num("pull_shrink", d.pull_shrink);
            if (d.pull_s <= 0.0f || d.pull_s_per_m < 0.0f || d.pull_max_s < d.pull_s || d.pull_lift_m < 0.0f ||
                d.pull_shrink <= 0.0f || d.pull_shrink > 1.0f)
                throw std::runtime_error("drops: pull_s > 0, pull_s_per_m and pull_lift_m >= 0, pull_max_s >= pull_s, "
                                         "0 < pull_shrink <= 1");
            if (p.has("keep_by")) d.keep_by = p.string("keep_by");
            if (p.has("max_thrown")) d.max_thrown = int(p.number("max_thrown"));
            if (d.merge_m < 0.0f || d.despawn_days <= 0.0f || d.size <= 0.02f || d.fade_s <= 0.0f)
                throw std::runtime_error("drops: merge_m >= 0, despawn_days, size and fade_s > 0");
            if (d.pop_up_ms < 0.0f || d.pop_out_ms < 0.0f || d.pop_spin < 0.0f || d.max_thrown < 1 ||
                d.max_thrown > 32 || d.settle_speed <= 0.0f || d.settle_s <= 0.0f || d.air_max_s <= 0.0f ||
                d.catch_grace_s < 0.0f)
                throw std::runtime_error("drops: pop_* >= 0, 1 <= max_thrown <= 32, settle_speed, "
                                         "settle_s and air_max_s > 0, catch_grace_s >= 0");
            // A closed vocabulary, refused on a typo: a misspelt shape
            // would leave it floating at the default in silence.
            if (p.has("float_kg_m3")) {
                static const char* kNames[DropTuning::kFloats] = {"bundle", "branch", "haunch", "fleece", "gib_meat", "gib_bone",
                                                 "gib_fleece", "grave", "lump", "gib_pebble", "held", "pouch"};
                const jsonlite::Value& fl = p.at("float_kg_m3");
                for (const auto& kv : fl.obj) {
                    const std::string& k = kv.first;
                    if (!k.empty() && k[0] == '_') continue;
                    int at = -1;
                    for (int s = 0; s < DropTuning::kFloats; ++s) if (k == kNames[s]) at = s;
                    if (at < 0) throw std::runtime_error("drops.float_kg_m3: no drop shape '" + k + "'");
                    const float v = float(fl.number(k));
                    if (v < 10.0f || v > 20000.0f)
                        throw std::runtime_error("drops.float_kg_m3." + k + ": 10..20000 kg/m^3");
                    d.float_kg_m3[at] = v;
                }
            }
        }
        if (root.has("buoyancy")) {
            const jsonlite::Value& p = root.at("buoyancy");
            auto num = [&](const char* k, float& v) { if (p.has(k)) v = float(p.number(k)); };
            BuoyancyTuning& b = buoyancy;
            num("water_kg_m3", b.water_kg_m3);
            num("linear_drag", b.linear_drag);
            num("angular_drag", b.angular_drag);
            num("carcass_kg_m3", b.carcass_kg_m3);
            if (b.water_kg_m3 < 100.0f || b.linear_drag < 0.0f || b.angular_drag < 0.0f || b.carcass_kg_m3 < 10.0f)
                throw std::runtime_error("buoyancy: water_kg_m3 >= 100, drags >= 0, carcass_kg_m3 >= 10");
        }
        if (root.has("conditions")) {
            const jsonlite::Value& p = root.at("conditions");
            ConditionTuning& c = conditions;
            held_keys(p, "conditions", {"bleed", "burn", "drain_s", "player", "hearth_s", "hearth_m"});
            auto num = [](const jsonlite::Value& o, const char* k, float& v) { if (o.has(k)) v = float(o.number(k)); };
            num(p, "drain_s", c.drain_s);
            num(p, "hearth_s", c.hearth_s);
            num(p, "hearth_m", c.hearth_m);
            if (p.has("player")) parse_condition_row(p.at("player"), "conditions.player", c.player);
            for (int k = 0; k < kConditions; ++k) {
                if (!p.has(condition_name(k))) continue;
                const jsonlite::Value& o = p.at(condition_name(k));
                const std::string who = std::string("conditions.") + condition_name(k);
                if (k == kBleeding) held_keys(o, who, {"time_s", "damage_s", "health_s", "run", "still"});
                else held_keys(o, who, {"time_s", "damage_s", "health_s", "rain", "roll_s", "garment_s"});
                num(o, "time_s", c.row[k].time_s);
                num(o, "damage_s", c.row[k].damage_s);
                num(o, "health_s", c.row[k].health_s);
                num(o, "run", c.bleed_run);
                num(o, "still", c.bleed_still);
                num(o, "rain", c.burn_rain);
                num(o, "roll_s", c.burn_roll_s);
                num(o, "garment_s", c.burn_garment_s);
                if (c.row[k].time_s <= 0.0f || c.row[k].damage_s < 0.0f || c.row[k].health_s < 0.0f)
                    throw std::runtime_error(who + ": time_s > 0, damage_s and health_s >= 0");
            }
            if (c.drain_s < 0.0f || c.bleed_run < 0.0f || c.bleed_still < 1.0f || c.burn_rain < 1.0f || c.burn_roll_s < 0.0f ||
                c.burn_garment_s < 0.0f || c.hearth_s < 0.0f || c.hearth_m < 0.0f)
                throw std::runtime_error("conditions: none under 0, and still and rain at least 1");
        }
        if (root.has("wear")) {
            const jsonlite::Value& p = root.at("wear");
            WearTuning& w = wear;
            held_keys(p, "wear", {"_note", "contacts", "dull_from", "dull_damage", "warn_at", "body", "repair_units", "station"});
            auto num = [&](const char* k, float& v) { if (p.has(k)) v = float(p.number(k)); };
            num("dull_from", w.dull_from);
            num("dull_damage", w.dull_damage);
            num("warn_at", w.warn_at);
            if (p.has("repair_units")) w.repair_units = int(p.number("repair_units"));
            if (p.has("station")) w.station = p.string("station");
            if (p.has("contacts")) {
                const jsonlite::Value& c = p.at("contacts");
                held_keys(c, "wear.contacts", {"axe", "weapon", "pick", "torch"});
                static const struct { const char* k; ToolUse use; } kUse[] = {
                    {"axe", ToolUse::Axe}, {"weapon", ToolUse::Weapon}, {"pick", ToolUse::Pick}, {"torch", ToolUse::Torch}};
                for (const auto& u : kUse) {
                    if (!c.has(u.k)) continue;
                    const jsonlite::Value& row = c.at(u.k);
                    parse_contacts(row, std::string("wear.contacts.") + u.k, w.contact[int(u.use)]);
                }
            }
            if (p.has("body")) {
                const jsonlite::Value& b = p.at("body");
                held_keys(b, "wear.body", {"head", "chest", "legs", "feet"});
                float sum = 0.0f;
                for (int k = 0; k < kWearSlots; ++k) sum += w.body[k] = b.has(wear_slot_name(k)) ? float(b.number(wear_slot_name(k))) : 0.0f;
                if (std::fabs(sum - 1.0f) > 1e-3f) throw std::runtime_error("wear.body: the shares add up to 1");
            }
            if (w.dull_from <= 0.0f || w.dull_from > 1.0f || w.dull_damage < 0.0f || w.dull_damage > 1.0f ||
                w.warn_at < 0.0f || w.warn_at >= 1.0f || w.repair_units < 1)
                throw std::runtime_error("wear: dull_from over 0 to 1, dull_damage 0 to 1, warn_at 0 to under 1, repair_units >= 1");
        }
        if (root.has("clock")) {
            const jsonlite::Value& c = root.at("clock");
            if (c.has("day_length_min")) day_length_s = float(c.number("day_length_min")) * 60.0f;
            if (day_length_s < 10.0f) throw std::runtime_error("clock.day_length_min is under 10 s");
            if (c.has("start_hour")) start_hour = float(c.number("start_hour"));
            if (start_hour < 0.0f || start_hour >= 24.0f)
                throw std::runtime_error("clock.start_hour must be in [0, 24)");
            if (c.has("sleep_wake_hour")) sleep_wake_hour = float(c.number("sleep_wake_hour"));
            if (c.has("sleep_latest_hour")) sleep_latest_hour = float(c.number("sleep_latest_hour"));
            // The latest hour to lie down is after midnight and before the
            // waking hour, or a sleep could wake the sleeper the evening before.
            if (sleep_wake_hour <= 0.0f || sleep_wake_hour >= 12.0f)
                throw std::runtime_error("clock.sleep_wake_hour must be in (0, 12)");
            if (sleep_latest_hour < 0.0f || sleep_latest_hour >= sleep_wake_hour)
                throw std::runtime_error("clock.sleep_latest_hour must be in [0, sleep_wake_hour)");
        }
        capabilities.clear();
        if (root.has("capabilities")) {
            const jsonlite::Value& c = root.at("capabilities");
            for (const auto& kv : c.obj) {
                if (kv.first.size() && kv.first[0] == '_') continue;
                capabilities.push_back(std::make_pair(kv.first, kv.second.type == jsonlite::Value::String
                                                                    ? kv.second.str : std::string()));
            }
        }
        const jsonlite::Array& list = root.array("items");
        for (size_t i = 0; i < list.size(); ++i) {
            const jsonlite::Value& e = list[i];
            ItemDef d;
            d.id = e.string("id");
            d.name = e.string("name");
            if (e.has("description")) d.description = e.string("description");
            if (e.has("world")) d.world = e.boolean("world");
            if (e.has("stack")) d.stack = int(e.number("stack"));
            if (d.stack < 1) throw std::runtime_error(d.id + ": stack must be at least 1");
            const std::string kind = e.has("kind") ? e.string("kind") : "resource";
            if (kind == "food") d.kind = ItemKind::Food;
            else if (kind == "tool") d.kind = ItemKind::Tool;
            else if (kind == "resource") d.kind = ItemKind::Resource;
            else if (kind == "wear") d.kind = ItemKind::Wear;
            else if (kind == "remedy") d.kind = ItemKind::Remedy;
            else throw std::runtime_error(d.id + ": kind is food, tool, wear, remedy or resource");
            if (d.kind == ItemKind::Wear) {
                const jsonlite::Value& w = e.at("wear");
                const std::string sl = w.string("slot");
                d.wear.slot = -1;
                for (int k = 0; k < kWearSlots; ++k) if (sl == wear_slot_name(k)) d.wear.slot = k;
                if (d.wear.slot < 0) throw std::runtime_error(d.id + ": wear.slot is head, chest, legs, feet or shield");
                d.wear.armor = w.has("armor") ? float(w.number("armor")) : 0.0f;
                // Weight took its place (docs/adr-033): refused, not ignored.
                if (w.has("stamina_cost")) throw std::runtime_error(d.id + ": wear.stamina_cost is gone, give it a weight_kg");
                d.wear.weight_kg = w.has("weight_kg") ? float(w.number("weight_kg")) : 0.0f;
                d.wear.noise_db = w.has("noise_db") ? float(w.number("noise_db")) : 0.0f;
                d.wear.poise = w.has("poise") ? float(w.number("poise")) : 0.0f;
                if (w.has("takes")) parse_damage_row(w.at("takes"), d.id + ": wear.takes", d.wear.takes.by);
                if (d.wear.poise < 0.0f) throw std::runtime_error(d.id + ": wear.poise must not be negative");
                if (d.wear.armor < 0.0f) throw std::runtime_error(d.id + ": wear.armor must not be negative");
                if (d.wear.weight_kg < 0.0f) throw std::runtime_error(d.id + ": wear.weight_kg must not be negative");
                if (d.wear.noise_db < 0.0f || d.wear.noise_db > 20.0f) throw std::runtime_error(d.id + ": wear.noise_db is 0 to 20");
                if (w.has("garment")) parse_garment(w.at("garment"), d.id, d.wear.look);
                if (w.has("shield")) parse_shield(w.at("shield"), d.id + ": wear.shield", d.wear.shield);
                if (d.wear.shield.has != (d.wear.slot == kWearShield)) throw std::runtime_error(d.id + ": a shield block and the shield slot go together");
                d.stack = 1;
            }
            if (d.kind == ItemKind::Food) {
                const jsonlite::Value& f = e.at("food");
                d.food.health = float(f.number("health"));
                d.food.stamina = float(f.number("stamina"));
                d.food.regen = f.has("regen") ? float(f.number("regen")) : 0.0f;
                d.food.duration_s = float(f.number("duration_s"));
                if (d.food.duration_s <= 0.0f) throw std::runtime_error(d.id + ": food.duration_s must be positive");
            }
            if (d.kind == ItemKind::Remedy) {
                const jsonlite::Value& r = e.at("remedy");
                held_keys(r, d.id + ": remedy", {"heal_s", "duration_s"});
                d.remedy.heal_s = float(r.number("heal_s"));
                d.remedy.duration_s = float(r.number("duration_s"));
                if (d.remedy.heal_s <= 0.0f || d.remedy.duration_s <= 0.0f)
                    throw std::runtime_error(d.id + ": remedy.heal_s and duration_s must be positive");
            }
            if (d.kind == ItemKind::Tool) {
                const std::string use = e.string("use");
                if (use == "axe") d.use = ToolUse::Axe;
                else if (use == "torch") d.use = ToolUse::Torch;
                else if (use == "dig") d.use = ToolUse::Dig;
                else if (use == "hammer") d.use = ToolUse::Hammer;
                else if (use == "weapon") d.use = ToolUse::Weapon;
                else if (use == "pick") d.use = ToolUse::Pick;
                else if (use == "bow") d.use = ToolUse::Bow;
                else throw std::runtime_error(d.id + ": a tool's use is axe, torch, dig, hammer, weapon, pick or bow");
                if (e.has("bow")) parse_bow(e.at("bow"), d.id, d.bow);
                if (d.bow.has != (d.use == ToolUse::Bow)) throw std::runtime_error(d.id + ": a `bow` block and the use \"bow\" go together");
                d.stack = 1;
                if (e.has("tool")) parse_tool_stats(e.at("tool"), d.id, d.tool);
                if (e.has("hands")) {
                    const std::string h = e.string("hands");
                    if (h == "light") d.hands = kHandsLight;
                    else if (h == "one") d.hands = kHandsOne;
                    else if (h == "two") d.hands = kHandsTwo;
                    else throw std::runtime_error(d.id + ": hands is light, one or two");
                }
            } else if (e.has("hands")) throw std::runtime_error(d.id + ": only a tool has hands");
            if (e.has("durability")) {
                d.durability = float(e.number("durability"));
                if ((d.kind != ItemKind::Tool && d.kind != ItemKind::Wear) || d.durability <= 0.0f)
                    throw std::runtime_error(d.id + ": durability is a tool's or a garment's, and over 0");
            }
            if (e.has("contacts")) {
                if (d.kind != ItemKind::Tool || d.durability <= 0.0f)
                    throw std::runtime_error(d.id + ": contacts are for a tool with a durability");
                parse_contacts(e.at("contacts"), d.id + ": contacts", d.contact);
            }
            if (e.has("repair")) {
                const jsonlite::Value& r = e.at("repair");
                held_keys(r, d.id + ": repair", {"item", "units", "station"});
                if (r.has("item")) d.repair_item = r.string("item");
                if (r.has("station")) d.repair_station = r.string("station");
                if (r.has("units")) d.repair_units = int(r.number("units"));
                if (d.durability <= 0.0f || d.repair_units < 0)
                    throw std::runtime_error(d.id + ": repair needs a durability, and units over 0");
            }
            if (e.has("held")) parse_held(e.at("held"), d.id, d.held);
            if (e.has("throw")) {
                // It flies and lies as its own held mesh, so it must have one,
                // and be a thing the hand can hold.
                // An ARROW is not: it flies point first, off a bow, and what a blow
                // of it is is a `tool` block all the same.
                if ((d.kind != ItemKind::Tool && d.kind != ItemKind::Resource) || !d.held.has)
                    throw std::runtime_error(d.id + ": only a tool with a `held` block can be thrown");
                parse_throw(e.at("throw"), d.id, d.thrown);
                if (d.kind == ItemKind::Resource) {
                    if (!d.thrown.point) throw std::runtime_error(d.id + ": what a bow looses flies \"point\" first");
                    if (e.has("tool")) parse_tool_stats(e.at("tool"), d.id, d.tool);
                }
            }
            if (e.has("clue")) {
                const jsonlite::Value& c = e.at("clue");
                d.clue_kind = c.string("kind");
                d.clue_pick = c.has("pick") ? c.string("pick") : std::string("seeded");
                if (d.clue_kind.empty()) throw std::runtime_error(d.id + ": a clue names a site kind");
                if (d.clue_pick != "seeded" && d.clue_pick != "nearest")
                    throw std::runtime_error(d.id + ": a clue's pick is \"seeded\" or \"nearest\"");
            }
            if (e.has("drop_colour")) {
                float c[4];
                parse_colour(e.string("drop_colour"), c);
                for (int k = 0; k < 3; ++k) d.drop_colour[k] = c[k];
                d.has_drop_colour = true;
            }
            if (e.has("drop_shape")) {
                // A closed vocabulary: a typo would otherwise draw a joint
                // of meat as a heap of logs and nobody would be told.
                const std::string sh = e.string("drop_shape");
                // The value is Drops::Shape's: a lump (ore) is 8, after the
                // gibs and the grave.
                static const char* kShapes[] = {"bundle", "branch", "haunch", "fleece"};
                d.drop_shape = -1;
                for (int k = 0; k < 4; ++k) if (sh == kShapes[k]) d.drop_shape = k;
                if (sh == "lump") d.drop_shape = 8;
                if (sh == "pouch") d.drop_shape = 11;
                if (d.drop_shape < 0)
                    throw std::runtime_error(d.id + ": drop_shape '" + sh +
                                             "' is not bundle, branch, haunch, fleece, lump or pouch");
            } else if (d.id == logs.wood_item) {
                d.drop_shape = 0;
            }
            if (e.has("grants")) {
                const jsonlite::Array& g = e.array("grants");
                for (size_t k = 0; k < g.size(); ++k) {
                    const std::string c = g[k].str;
                    if (!is_capability(c))
                        throw std::runtime_error(d.id + ": grants '" + c + "', which is not in `capabilities`");
                    d.grants.push_back(c);
                }
            }
            if (e.has("icon")) {
                const jsonlite::Array& ic = e.array("icon");
                for (size_t k = 0; k < ic.size(); ++k) d.icon.push_back(parse_shape(ic[k]));
            }
            if (find(d.id) >= 0) throw std::runtime_error(d.id + " twice");
            items_.push_back(d);
        }
        // A dig's yield names an item: a typo would dig and give nothing.
        for (const ItemDef& d : items_)
            if (!d.tool.dig_item.empty() && find(d.tool.dig_item) < 0)
                throw std::runtime_error(d.id + ": dig.yield names unknown item " + d.tool.dig_item);
        for (const ItemDef& d : items_)
            if (d.bow.has && (find(d.bow.ammo) < 0 || !(*this)[find(d.bow.ammo)].thrown.point))
                throw std::runtime_error(d.id + ": bow.ammo '" + d.bow.ammo + "' is not an item with a point-first throw");
        for (const ItemDef& d : items_)
            if (!d.repair_item.empty() && find(d.repair_item) < 0)
                throw std::runtime_error(d.id + ": repair names unknown item " + d.repair_item);
        if (root.has("start")) {
            const jsonlite::Array& st = root.array("start");
            for (size_t i = 0; i < st.size(); ++i) {
                StartItem s;
                s.id = st[i].string("item");
                if (st[i].has("count")) s.count = int(st[i].number("count"));
                if (st[i].has("slot")) s.slot = int(st[i].number("slot"));
                if (find(s.id) < 0) throw std::runtime_error("start names unknown item " + s.id);
                start.push_back(s);
            }
        }
    } catch (const std::exception& e) {
        error = std::string(path) + ": " + e.what();
        return false;
    }
    return true;
}

const PlayerTuning::Load& PlayerTuning::load_for(float kg) const {
    // A gram's slack: the lines are meant to be met exactly by sums of pieces.
    for (const Load& l : loads) if (kg <= l.to_kg + 1e-3f) return l;
    return loads.back();
}

int ItemTable::find(const std::string& id) const {
    for (size_t i = 0; i < items_.size(); ++i)
        if (items_[i].id == id) return int(i);
    return -1;
}

}  // namespace player
}  // namespace engine

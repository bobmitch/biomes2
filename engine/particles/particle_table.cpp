#include "engine/particles/particle_table.h"

#include "worldgen/assign/json_lite.h"

#include <cmath>
#include <stdexcept>

namespace engine {
namespace particles {

namespace {

// Authored colours are sRGB as typed, linearised at load, like every other
// colour in the engine (CLAUDE.md, "Light in physical units").
float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

Layer parse_layer(const std::string& s) {
    if (s == "ballistic") return Layer::Ballistic;
    if (s == "ambient") return Layer::Ambient;
    if (s == "medium") return Layer::Medium;
    throw std::runtime_error("layer '" + s + "': ballistic, ambient or medium");
}

Cut parse_cut(const std::string& s) {
    if (s == "disc") return Cut::Disc;
    if (s == "triangle") return Cut::Triangle;
    throw std::runtime_error("cut '" + s + "': disc or triangle");
}

Draw parse_draw(const std::string& s) {
    if (s == "cutout") return Draw::Cutout;
    if (s == "additive") return Draw::Additive;
    if (s == "cloud") return Draw::Cloud;
    throw std::runtime_error("draw '" + s + "': cutout, additive or cloud");
}

EmitShape parse_shape(const std::string& s) {
    if (s == "point") return EmitShape::Point;
    if (s == "cone") return EmitShape::Cone;
    if (s == "sphere") return EmitShape::Sphere;
    if (s == "disc") return EmitShape::Disc;
    throw std::runtime_error("emit shape '" + s + "': point, cone, sphere or disc");
}

Collide parse_collide(const std::string& s) {
    if (s == "none") return Collide::None;
    if (s == "bounce") return Collide::Bounce;
    if (s == "stick") return Collide::Stick;
    if (s == "die") return Collide::Die;
    throw std::runtime_error("collide '" + s + "': none, bounce, stick or die");
}

LightMode parse_light(const std::string& s) {
    if (s == "none") return LightMode::None;
    if (s == "group") return LightMode::Group;
    if (s == "each") return LightMode::Each;
    throw std::runtime_error("light '" + s + "': none, group or each");
}

// A [lo, hi] pair. A single number is a degenerate range, which reads
// better in the file than writing [2, 2].
Range parse_range(const jsonlite::Value& e, const char* key, Range def) {
    if (!e.has(key)) return def;
    const jsonlite::Value& v = e.at(key);
    if (v.type == jsonlite::Value::Number) {
        Range r;
        r.lo = r.hi = float(v.num);
        return r;
    }
    const jsonlite::Array& a = e.array(key);
    if (a.size() != 2)
        throw std::runtime_error(std::string(key) + " is [lo, hi] or one number");
    Range r;
    r.lo = float(a[0].num);
    r.hi = float(a[1].num);
    if (r.hi < r.lo)
        throw std::runtime_error(std::string(key) + ": hi is below lo");
    return r;
}

}  // namespace

const char* layer_name(Layer l) {
    switch (l) {
        case Layer::Ballistic: return "ballistic";
        case Layer::Ambient: return "ambient";
        default: return "medium";
    }
}
const char* cut_name(Cut c) { return c == Cut::Disc ? "disc" : "triangle"; }

const char* draw_name(Draw d) {
    return d == Draw::Cutout ? "cutout" : (d == Draw::Additive ? "additive" : "cloud");
}
const char* shape_name(EmitShape s) {
    switch (s) {
        case EmitShape::Point: return "point";
        case EmitShape::Cone: return "cone";
        case EmitShape::Sphere: return "sphere";
        default: return "disc";
    }
}
const char* collide_name(Collide c) {
    switch (c) {
        case Collide::None: return "none";
        case Collide::Bounce: return "bounce";
        case Collide::Stick: return "stick";
        default: return "die";
    }
}
const char* light_name(LightMode m) {
    switch (m) {
        case LightMode::None: return "none";
        case LightMode::Group: return "group";
        default: return "each";
    }
}

int ParticleTable::find(const std::string& id) const {
    for (size_t i = 0; i < kinds.size(); ++i)
        if (kinds[i].id == id) return int(i);
    return -1;
}

bool ParticleTable::load(const char* path, std::string& error) {
    std::vector<ParticleKind> loaded;
    int total = 40000;
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.has("budget")) {
            const jsonlite::Value& b = root.at("budget");
            if (b.has("total")) total = int(b.number("total"));
            if (total <= 0) throw std::runtime_error("budget.total must be above 0");
        }

        for (const jsonlite::Value& e : root.array("kinds")) {
            ParticleKind k;
            k.id = e.string("id");
            if (k.id.empty()) throw std::runtime_error("a kind with an empty id");
            for (const ParticleKind& prev : loaded)
                if (prev.id == k.id) throw std::runtime_error("kind '" + k.id + "' twice");

            // From here on every error names the row.
            try {
                if (e.has("layer")) k.layer = parse_layer(e.string("layer"));
                // An unimplemented layer fails HERE rather than drawing
                // nothing at runtime, which is the kind of silence that
                // costs an afternoon.
                if (k.layer == Layer::Ambient)
                    throw std::runtime_error("layer 'ambient' is ADR-008 phase 5; not built yet");
                if (k.layer == Layer::Medium)
                    throw std::runtime_error("layer 'medium' is ADR-008 phases 6-7; not built yet");
                if (e.has("draw")) k.draw = parse_draw(e.string("draw"));
                if (e.has("cut")) k.cut = parse_cut(e.string("cut"));

                k.size_m = parse_range(e, "size_m", k.size_m);
                k.life_s = parse_range(e, "life_s", k.life_s);
                if (k.size_m.lo <= 0.0f) throw std::runtime_error("size_m must be above 0");
                if (k.life_s.lo <= 0.0f) throw std::runtime_error("life_s must be above 0");

                if (e.has("colour")) {
                    const jsonlite::Array& c = e.array("colour");
                    if (c.size() != 3) throw std::runtime_error("colour is [r, g, b], sRGB 0-255");
                    for (int i = 0; i < 3; ++i) {
                        const double v = c[size_t(i)].num;
                        if (v < 0.0 || v > 255.0)
                            throw std::runtime_error("colour is sRGB 0-255");
                        k.colour[i] = srgb_to_linear(float(v) / 255.0f);
                    }
                }

                if (e.has("emit")) {
                    const jsonlite::Value& m = e.at("emit");
                    if (m.has("shape")) k.emit.shape = parse_shape(m.string("shape"));
                    if (m.has("half_angle_deg")) k.emit.half_angle_deg = float(m.number("half_angle_deg"));
                    if (m.has("radius_m")) k.emit_radius_m = float(m.number("radius_m"));
                    if (k.emit_radius_m < 0.0f)
                        throw std::runtime_error("emit.radius_m must not be negative");
                    k.emit.speed = parse_range(m, "speed", k.emit.speed);
                    k.emit.count = parse_range(m, "count", k.emit.count);
                    if (k.emit.half_angle_deg < 0.0f || k.emit.half_angle_deg > 180.0f)
                        throw std::runtime_error("emit.half_angle_deg is 0 to 180");
                    if (k.emit.speed.lo < 0.0f) throw std::runtime_error("emit.speed must not be negative");
                    if (k.emit.count.lo < 1.0f) throw std::runtime_error("emit.count must be at least 1");
                }

                if (e.has("forces")) {
                    for (const jsonlite::Value& fv : e.array("forces")) {
                        const std::string& f = fv.str;
                        if (f == "gravity") k.gravity = true;
                        else if (f == "drag") k.drag_on = true;
                        else if (f == "wind") k.wind = true;
                        else if (f == "buoyancy") k.buoyant = true;
                        else if (f == "flutter") k.flutter_on = true;
                        else throw std::runtime_error(
                            "force '" + f + "': gravity, drag, wind, buoyancy or flutter");
                    }
                }
                if (e.has("drag")) k.drag = float(e.number("drag"));
                if (e.has("buoyancy")) k.buoyancy = float(e.number("buoyancy"));
                if (e.has("flutter")) k.flutter = float(e.number("flutter"));
                if (k.drag < 0.0f) throw std::runtime_error("drag must not be negative");

                if (e.has("collide")) k.collide = parse_collide(e.string("collide"));
                if (e.has("restitution")) k.restitution = float(e.number("restitution"));
                if (e.has("friction")) k.friction = float(e.number("friction"));
                if (k.restitution < 0.0f || k.restitution > 1.0f)
                    throw std::runtime_error("restitution is 0 to 1");
                if (k.friction < 0.0f) throw std::runtime_error("friction must not be negative");

                if (e.has("on_hit")) {
                    const jsonlite::Value& h = e.at("on_hit");
                    k.on_hit.kind_id = h.string("kind");
                    if (h.has("chance")) k.on_hit.chance = float(h.number("chance"));
                    if (k.on_hit.chance < 0.0f || k.on_hit.chance > 1.0f)
                        throw std::runtime_error("on_hit.chance is 0 to 1");
                    if (k.collide == Collide::None)
                        throw std::runtime_error("on_hit needs a collide other than 'none'");
                }

                if (e.has("light")) {
                    const jsonlite::Value& l = e.at("light");
                    k.light.mode = parse_light(l.string("mode"));
                    if (l.has("lumens")) k.light.lumens = float(l.number("lumens"));
                    if (l.has("range_m")) k.light.range_m = float(l.number("range_m"));
                    if (l.has("max_lights")) k.light.max_lights = int(l.number("max_lights"));
                    if (l.has("lumens_max")) k.light.lumens_max = float(l.number("lumens_max"));
                    if (l.has("shadow")) k.light.shadow = l.boolean("shadow");
                    if (k.light.mode != LightMode::None) {
                        // Decision 7: every row that casts light declares a
                        // count cap AND a lumens ceiling, so a kind cannot
                        // quietly take the budget fires and torches need.
                        if (k.light.lumens <= 0.0f || k.light.range_m <= 0.0f)
                            throw std::runtime_error("light: lumens and range_m must be above 0");
                        if (k.light.max_lights < 1)
                            throw std::runtime_error("light.max_lights must be at least 1");
                        // max_lights is how many GROUPS the kind may hold,
                        // one light each: two fires throwing the same spark
                        // row want a light apiece, and one centroid over
                        // both would hang in the air between them.
                        if (k.light.max_lights > kMaxLightGroups)
                            throw std::runtime_error("light.max_lights is over kMaxLightGroups");
                        if (k.light.lumens_max < k.light.lumens)
                            throw std::runtime_error("light.lumens_max is below one particle's lumens");
                        // "Two to four, not two hundred."
                        if (k.light.mode == LightMode::Each && k.light.max_lights > 4)
                            throw std::runtime_error(
                                "light 'each': max_lights is 4 at most (decision 7)");
                    }
                }

                if (e.has("budget")) k.budget = int(e.number("budget"));
                if (k.budget <= 0) throw std::runtime_error("budget must be above 0");
                if (k.budget > total)
                    throw std::runtime_error("budget is over the global budget.total");
                // AFTER the budget is known: `each` finds its newest live
                // few by scanning the kind's ring on one thread
                // (particles.hlsl says why), which is only cheap on a
                // small ring -- and decision 7 wants it small anyway.
                if (k.light.mode == LightMode::Each && k.budget > kMaxEachBudget)
                    throw std::runtime_error("light 'each': the kind's budget is over "
                                             "kMaxEachBudget (decision 7 wants a few, not hundreds)");
            } catch (const std::exception& ex) {
                throw std::runtime_error("kind '" + k.id + "': " + ex.what());
            }
            loaded.push_back(k);
        }
        if (loaded.empty()) throw std::runtime_error("no kinds");

        // Second pass: a row may name a kind declared after it.
        for (ParticleKind& k : loaded) {
            if (k.on_hit.kind_id.empty()) continue;
            int found = -1;
            for (size_t i = 0; i < loaded.size(); ++i)
                if (loaded[i].id == k.on_hit.kind_id) { found = int(i); break; }
            if (found < 0)
                throw std::runtime_error("kind '" + k.id + "': on_hit names no kind '" +
                                         k.on_hit.kind_id + "'");
            if (found == int(&k - loaded.data()))
                throw std::runtime_error("kind '" + k.id + "': on_hit names itself");
            // A LIGHTING kind cannot be thrown by on_hit. Which group a
            // particle belongs to is assigned by the CPU when it queues the
            // burst, and an on_hit burst is spawned on the GPU from a
            // collision the CPU never sees, so such a particle would have
            // no group and light nothing -- silently. Loud at load instead
            // (the layer check above is here for the same reason). Whoever
            // wants it gives the hit a group of its own, which is a real
            // piece of work and not a line.
            if (loaded[size_t(found)].light.mode != LightMode::None)
                throw std::runtime_error("kind '" + k.id + "': on_hit names '" +
                                         k.on_hit.kind_id +
                                         "', which casts light -- a kind thrown by on_hit has no "
                                         "emitter group to light from");
            k.on_hit.kind = found;
        }
    } catch (const std::exception& ex) {
        error = std::string(path) + ": " + ex.what();
        return false;
    }
    kinds.swap(loaded);
    total_budget = total;
    return true;
}

}  // namespace particles
}  // namespace engine

#include "engine/mobs/creature_table.h"

#include "worldgen/assign/archetypes.h"
#include "worldgen/assign/json_lite.h"

#include <cstdlib>
#include <stdexcept>

namespace engine {
namespace mobs {

namespace {

Move parse_move(const std::string& s) {
    if (s == "ground") return Move::Ground;
    if (s == "amphibious") return Move::Amphibious;
    if (s == "water_surface") return Move::WaterSurface;
    if (s == "water_deep") return Move::WaterDeep;
    if (s == "air") return Move::Air;
    throw std::runtime_error("move '" + s + "': ground, amphibious, water_surface, water_deep or air");
}

Size parse_size(const std::string& s) {
    if (s == "small") return Size::Small;
    if (s == "human") return Size::Human;
    if (s == "large") return Size::Large;
    if (s == "giant") return Size::Giant;
    throw std::runtime_error("size '" + s + "': small, human or large");
}

// "#rrggbb", sRGB as typed.
void parse_rgb(const std::string& s, float out[3], const std::string& who) {
    if (s.size() != 7 || s[0] != '#') throw std::runtime_error(who + ": colour " + s + " is not #rrggbb");
    for (int k = 0; k < 3; ++k)
        out[k] = float(std::strtol(s.substr(size_t(1 + 2 * k), 2).c_str(), nullptr, 16)) / 255.0f;
}

void parse_body(const jsonlite::Value& b, QuadBody& q, const std::string& who) {
    auto num = [&](const char* key, float& v) { if (b.has(key)) v = float(b.number(key)); };
    num("length", q.length);
    num("height", q.height);
    num("girth", q.girth);
    num("depth", q.depth);
    num("leg_r", q.leg_r);
    num("neck", q.neck);
    num("neck_r", q.neck_r);
    num("head", q.head);
    num("head_r", q.head_r);
    num("ear", q.ear);
    num("tail", q.tail);
    num("fleece", q.fleece);
    num("horns", q.horns);
    num("horn_r", q.horn_r);
    num("saddle", q.saddle);
    if (q.length < 0.1f || q.height < 0.15f || q.girth < 0.03f || q.depth < 0.5f || q.leg_r < 0.005f ||
        q.neck < 0.02f || q.head < 0.05f || q.head_r < 0.02f || q.fleece < 0.0f || q.fleece > 1.0f ||
        q.horns < 0.0f || q.saddle < 0.0f || q.saddle > 1.0f || q.height > 4.0f || q.length > 6.0f)
        throw std::runtime_error(who + ": a body's numbers are out of range (length >= 0.1, height in [0.15, 4], "
                                       "girth >= 0.03, depth >= 0.5, fleece and saddle 0..1, horns >= 0)");
    if (b.has("colours")) {
        const jsonlite::Value& c = b.at("colours");
        auto col = [&](const char* key, float v[3]) { if (c.has(key)) parse_rgb(c.string(key), v, who); };
        col("coat", q.coat);
        col("belly", q.belly);
        col("face", q.face);
        col("muzzle", q.muzzle);
        col("legs", q.legs);
        col("saddle", q.saddle_c);
        col("horn", q.horn);
        col("hoof", q.hoof);
        col("eye", q.eye);
    }
}

void parse_satyr(const jsonlite::Value& b, SatyrBody& q, const std::string& who) {
    for (const auto& kv : b.obj) {
        bool ok = !kv.first.empty() && kv.first[0] == '_';
        for (const char* k : {"horns", "horn_r", "ear", "pipes", "satchel", "colours"}) ok = ok || kv.first == k;
        if (!ok) throw std::runtime_error(who + ": a satyr's body has no '" + kv.first + "'");
    }
    if (b.has("horns")) q.horns = float(b.number("horns"));
    if (b.has("horn_r")) q.horn_r = float(b.number("horn_r"));
    if (b.has("ear")) q.ear = float(b.number("ear"));
    if (b.has("pipes")) q.pipes = b.boolean("pipes");
    if (b.has("satchel")) q.satchel = b.boolean("satchel");
    if (!(q.horns >= 0.05f && q.horns <= 1.5f && q.horn_r >= 0.005f && q.horn_r <= 0.08f && q.ear >= 0.03f && q.ear <= 0.3f))
        throw std::runtime_error(who + ": horns 0.05..1.5 m, horn_r 0.005..0.08, ear 0.03..0.3");
    if (b.has("colours")) {
        const jsonlite::Value& c = b.at("colours");
        auto col = [&](const char* key, float v[3]) { if (c.has(key)) parse_rgb(c.string(key), v, who); };
        col("coat", q.coat);
        col("dark", q.dark);
        col("shank", q.shank);
        col("horn", q.horn);
        col("hoof", q.hoof);
        col("skin", q.skin);
    }
}

}  // namespace

const StarLevel& CreatureTable::level(int s) const {
    static const StarLevel none;
    if (s <= 0 || stars.empty()) return none;
    return stars[size_t(s > int(stars.size()) ? int(stars.size()) : s) - 1];
}

int CreatureTable::max_stars(int kind) const {
    const int n = int(stars.size());
    if (kind < 0 || size_t(kind) >= kinds.size()) return 0;
    const int m = kinds[size_t(kind)].max_stars;
    return m < 0 || m > n ? n : m;
}

namespace {
bool relates(const CreatureTable& t, const CreatureKind::Relation& r, int a, int b) {
    if (a < 0 || b < 0 || size_t(a) >= t.kinds.size() || size_t(b) >= t.kinds.size()) return false;
    for (int k : r.kinds)
        if (k == b) return true;
    if (a == b) return false;
    // A person is feared or hunted only by name (ADR-022 decision 8): a
    // wolf that hunts `any` does not go for the hermit.
    if (t.kinds[size_t(b)].npc) return false;
    if (r.any) return true;
    if (r.foreign) {
        const int ha = t.kinds[size_t(a)].home, hb = t.kinds[size_t(b)].home;
        if (ha >= 0 && hb >= 0 && ha != hb) return true;
    }
    return false;
}
}  // namespace

bool CreatureTable::fears(int a, int b) const {
    return a >= 0 && size_t(a) < kinds.size() && relates(*this, kinds[size_t(a)].fears, a, b);
}
bool CreatureTable::hunts(int a, int b) const {
    return a >= 0 && size_t(a) < kinds.size() && relates(*this, kinds[size_t(a)].hunts, a, b);
}

int CreatureTable::find(const std::string& id) const {
    for (size_t i = 0; i < kinds.size(); ++i)
        if (kinds[i].id == id) return int(i);
    // A name a kind used to go by (its `was`): an old save's mouflon is a goat.
    for (size_t i = 0; i < kinds.size(); ++i)
        for (const std::string& w : kinds[i].was)
            if (w == id) return int(i);
    return -1;
}

bool CreatureTable::load(const char* path, const worldgen::ArchetypeTable& biomes, std::string& error) {
    // The relations name kinds, which may come later in the list: kept as
    // names until every kind is read.
    std::vector<std::vector<std::string> > fear_names, hunt_names;
    kinds.clear();
    spawns.clear();
    stars.clear();
    poise_back_s = 6.0f;
    poise_immune_s = 1.5f;
    zones = ZoneTuning();
    gore = GoreTuning();
    tougher = 0.3f;
    company_m = 100.0f;
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.has("gore")) {
            const jsonlite::Value& g = root.at("gore");
            auto num = [&](const char* key, float& v) { if (g.has(key)) v = float(g.number(key)); };
            auto inum = [&](const char* key, int& v) { if (g.has(key)) v = int(g.number(key)); };
            num("swell_after_s", gore.swell_after_s);
            num("swell_s", gore.swell_s);
            num("swell", gore.swell);
            num("twitch_deg", gore.twitch_deg);
            num("chunks_per_kg", gore.chunks_per_kg);
            inum("chunks_min", gore.chunks_min);
            inum("chunks_max", gore.chunks_max);
            if (g.has("chunk_m")) {
                const jsonlite::Array& c = g.array("chunk_m");
                if (c.size() != 2) throw std::runtime_error("gore: chunk_m is [min, max]");
                gore.chunk_m[0] = float(c[0].num);
                gore.chunk_m[1] = float(c[1].num);
            }
            num("chunk_life_s", gore.chunk_life_s);
            inum("max_chunks", gore.max_chunks);
            num("blast_m", gore.blast_m);
            num("blast_speed", gore.blast_speed);
            num("blast_lift", gore.blast_lift);
            num("knock_ms", gore.knock_ms);
            num("fade_s", gore.fade_s);
            inum("splats", gore.splats);
            num("splat_reach_m", gore.splat_reach_m);
            num("splat_life_s", gore.splat_life_s);
            if (g.has("splat_m")) {
                const jsonlite::Array& c = g.array("splat_m");
                if (c.size() != 2) throw std::runtime_error("gore: splat_m is [min, max]");
                gore.splat_m[0] = float(c[0].num);
                gore.splat_m[1] = float(c[1].num);
            }
            if (gore.splats < 0 || gore.splats > 64 || gore.splat_reach_m <= 0.0f || gore.splat_life_s <= 0.0f ||
                gore.splat_m[0] <= 0.02f || gore.splat_m[1] < gore.splat_m[0] || gore.splat_m[1] > 4.0f)
                throw std::runtime_error("gore: 0..64 splats, splat_reach_m and splat_life_s > 0, "
                                         "0.02 < splat_m min <= max <= 4");
            if (gore.swell_after_s < 0.0f || gore.swell_s <= 0.0f || gore.swell < 1.0f || gore.swell > 2.0f ||
                gore.chunks_per_kg < 0.0f || gore.chunks_min < 0 || gore.chunks_max < gore.chunks_min ||
                gore.chunk_m[0] <= 0.01f || gore.chunk_m[1] < gore.chunk_m[0] || gore.chunk_m[1] > 1.0f ||
                gore.chunk_life_s <= 0.0f || gore.max_chunks < 1 || gore.max_chunks > 1024 ||
                gore.blast_m < 0.0f || gore.blast_speed < 0.0f || gore.fade_s <= 0.0f)
                throw std::runtime_error("gore: swell 1..2, swell_s and fade_s > 0, 0 <= chunks_min <= chunks_max, "
                                         "0.01 < chunk_m min <= max <= 1, chunk_life_s > 0, 1..1024 max_chunks, "
                                         "blast_m and blast_speed >= 0");
        }
        if (root.has("zones")) {
            const jsonlite::Value& z = root.at("zones");
            if (z.has("size_m")) zones.size_m = float(z.number("size_m"));
            if (z.has("active_m")) zones.active_m = float(z.number("active_m"));
            if (z.has("release_m")) zones.release_m = float(z.number("release_m"));
            if (z.has("max_drawn")) zones.max_drawn = int(z.number("max_drawn"));
            if (z.has("clear_of_build_m")) zones.clear_of_build_m = float(z.number("clear_of_build_m"));
            if (zones.clear_of_build_m < 0.0f) throw std::runtime_error("zones: clear_of_build_m >= 0");
            if (zones.size_m < 8.0f || zones.active_m <= 0.0f || zones.release_m < zones.active_m)
                throw std::runtime_error("zones: size_m >= 8, active_m > 0, release_m >= active_m");
        }
        if (root.has("company")) {
            const jsonlite::Value& z = root.at("company");
            if (z.has("tougher")) tougher = float(z.number("tougher"));
            if (z.has("near_m")) company_m = float(z.number("near_m"));
            if (tougher < 0.0f || tougher > 10.0f || company_m < 0.0f) throw std::runtime_error("company: tougher 0..10, near_m >= 0");
        }
        if (root.has("poise")) {
            const jsonlite::Value& z = root.at("poise");
            if (z.has("back_s")) poise_back_s = float(z.number("back_s"));
            if (z.has("immune_s")) poise_immune_s = float(z.number("immune_s"));
            if (poise_back_s <= 0.0f || poise_immune_s < 0.0f) throw std::runtime_error("poise: back_s > 0, immune_s >= 0");
        }
        if (root.has("stars")) {
            for (const jsonlite::Value& e : root.array("stars")) {
                StarLevel L;
                auto num = [&](const char* key, float& v) { if (e.has(key)) v = float(e.number(key)); };
                num("chance", L.chance);
                num("health", L.health);
                num("damage", L.damage);
                num("drops", L.drops);
                num("scale", L.scale);
                num("poise", L.poise);
                if (L.poise <= 0.0f) throw std::runtime_error("stars: poise > 0");
                if (L.chance < 0.0f || L.chance > 1.0f || L.health <= 0.0f || L.damage < 0.0f ||
                    L.drops < 0.0f || L.scale <= 0.1f || L.scale > 4.0f)
                    throw std::runtime_error("stars: chance 0..1, health > 0, damage and drops >= 0, scale in (0.1, 4]");
                stars.push_back(L);
            }
            if (stars.size() > 7) throw std::runtime_error("stars: seven at most");
        }
        for (const jsonlite::Value& e : root.array("kinds")) {
            CreatureKind k;
            k.id = e.string("id");
            k.name = e.has("name") ? e.string("name") : k.id;
            if (find(k.id) >= 0) throw std::runtime_error("kind '" + k.id + "' twice");
            auto num = [&](const char* key, float& v) { if (e.has(key)) v = float(e.number(key)); };
            if (e.has("model")) k.model = e.string("model");
            if (k.model != "player" && k.model != "quadruped" && k.model != "satyr")
                throw std::runtime_error(k.id + ": model is 'player', 'quadruped' or 'satyr'");
            if (k.satyr() && e.has("body")) parse_satyr(e.at("body"), k.satyr_body, k.id);
            if (k.quadruped()) {
                if (!e.has("body")) throw std::runtime_error(k.id + ": a quadruped needs a body block");
                parse_body(e.at("body"), k.body, k.id);
            }
            if (e.has("tint")) {
                const jsonlite::Array& t = e.array("tint");
                if (t.size() != 3) throw std::runtime_error(k.id + ": tint is [r, g, b]");
                for (int c = 0; c < 3; ++c) k.tint[c] = float(t[size_t(c)].num);
            }
            if (e.has("move")) k.move = parse_move(e.string("move"));
            if (e.has("size")) k.size = parse_size(e.string("size"));
            num("health", k.health);
            num("poise", k.poise);
            num("stagger_s", k.stagger_s);
            if (k.poise < 0.0f || k.stagger_s <= 0.0f || k.stagger_s > 5.0f)
                throw std::runtime_error(k.id + ": poise >= 0, stagger_s over 0 and at most 5");
            num("hide", k.hide);
            if (e.has("takes")) parse_damage_row(e.at("takes"), k.id + ": takes", k.takes.by);
            if (e.has("on_fire")) {
                const std::string f = e.string("on_fire");
                if (f == "fight") k.on_fire = OnFire::Fight;
                else if (f == "panic") k.on_fire = OnFire::Panic;
                else if (f == "water") k.on_fire = OnFire::Water;
                else throw std::runtime_error(k.id + ": on_fire is fight, panic or water, not '" + f + "'");
            }
            if (e.has("gives_in")) parse_condition_row(e.at("gives_in"), k.id + ": gives_in", k.gives_in);
            if (k.hide < 0.0f) throw std::runtime_error(k.id + ": hide >= 0");
            num("scale", k.scale);
            if (k.scale <= 0.1f || k.scale > 4.0f) throw std::runtime_error(k.id + ": scale must be in (0.1, 4]");
            num("tempo", k.tempo);
            if (e.has("hair")) k.hair = e.string("hair");
            if (e.has("pelt")) k.pelt = e.string("pelt");
            if (e.has("holds")) k.holds = e.string("holds");
            if (k.tempo < 0.1f || k.tempo > 4.0f) throw std::runtime_error(k.id + ": tempo must be in [0.1, 4]");
            num("walk_speed", k.walk_speed);
            num("run_speed", k.run_speed);
            num("hear_range_m", k.hear_range_m);
            num("hear_threshold_db", k.hear_threshold_db);
            num("view_range_m", k.view_range_m);
            num("view_cone_deg", k.view_cone_deg);
            num("dark_gain", k.dark_gain);
            num("view_vertical_deg", k.view_vertical_deg);
            if (e.has("attack")) {
                const jsonlite::Value& a = e.at("attack");
                auto anum = [&](const char* key, float& v) { if (a.has(key)) v = float(a.number(key)); };
                anum("damage", k.attack.damage);
                anum("poise", k.attack.poise);
                if (a.has("types")) parse_damage_mix(a.at("types"), k.id + ": attack types", k.attack.types);
                if (a.has("builds")) parse_condition_row(a.at("builds"), k.id + ": attack builds", k.attack.builds);
                if (k.attack.poise < 0.0f) throw std::runtime_error(k.id + ": attack poise >= 0");
                anum("reach_m", k.attack.reach_m);
                anum("windup_s", k.attack.windup_s);
                anum("recover_s", k.attack.recover_s);
                anum("arc_deg", k.attack.arc_deg);
                anum("stamina", k.attack.stamina);
                anum("commit_s", k.attack.commit_s);
                anum("follow_s", k.attack.follow_s);
                anum("leap_m", k.attack.leap_m);
                anum("leap_s", k.attack.leap_s);
                anum("track_deg", k.attack.track_deg);
                if (a.has("advance")) {
                    const std::string g = a.string("advance");
                    if (g != "walk" && g != "run") throw std::runtime_error(k.id + ": attack advance is walk or run");
                    k.attack.advance = g == "run" ? 2 : 1;
                }
                if (k.attack.follow_s < 0.0f || k.attack.leap_m < 0.0f || k.attack.track_deg <= 0.0f || k.attack.track_deg > 360.0f)
                    throw std::runtime_error(k.id + ": attack follow_s and leap_m >= 0, track_deg in (0, 360]");
                if (k.attack.leap_m > 0.0f && (k.attack.advance || k.attack.leap_s <= 0.0f || k.attack.leap_s > k.attack.windup_s))
                    throw std::runtime_error(k.id + ": a leap is from a standstill (no advance), its leap_s in (0, windup_s]");
                if (a.has("move")) k.attack.move = a.string("move");
                if (a.has("commit_s") && (k.attack.commit_s < 0.0f || k.attack.commit_s > k.attack.windup_s))
                    throw std::runtime_error(k.id + ": attack commit_s is 0 to windup_s");
                if (k.attack.damage < 0.0f || k.attack.reach_m <= 0.0f || k.attack.windup_s < 0.0f ||
                    k.attack.recover_s < 0.0f || k.attack.arc_deg <= 0.0f || k.attack.stamina < 0.0f)
                    throw std::runtime_error(k.id + ": attack damage and stamina >= 0, reach_m and arc_deg > 0");
            }
            if (e.has("script")) k.script = e.string("script");
            {
                auto names = [&](const char* key) {
                    std::vector<std::string> v;
                    if (e.has(key))
                        for (const jsonlite::Value& n : e.array(key)) v.push_back(n.str);
                    return v;
                };
                fear_names.push_back(names("fears"));
                hunt_names.push_back(names("hunts"));
                if (e.has("home")) k.home_name = e.string("home");
            }
            if (e.has("was"))
                for (const jsonlite::Value& w : e.array("was")) k.was.push_back(w.str);
            if (e.has("npc")) k.npc = e.boolean("npc");
            if (e.has("max_stars")) {
                k.max_stars = int(e.number("max_stars"));
                if (k.max_stars < 0) throw std::runtime_error(k.id + ": max_stars >= 0");
            }
            if (e.has("drops")) {
                for (const jsonlite::Value& d : e.array("drops")) {
                    CreatureKind::Drop dr;
                    dr.item = d.string("item");
                    if (d.has("count")) {
                        const jsonlite::Array& c = d.array("count");
                        if (c.size() != 2) throw std::runtime_error(k.id + ": a drop's count is [min, max]");
                        dr.count_min = int(c[0].num);
                        dr.count_max = int(c[1].num);
                    }
                    if (d.has("chance")) dr.chance = float(d.number("chance"));
                    if (d.has("star_chance")) dr.star_chance = float(d.number("star_chance"));
                    if (dr.star_chance < 0.0f || dr.star_chance > 1.0f)
                        throw std::runtime_error(k.id + ": a drop's star_chance is 0..1");
                    if (dr.item.empty() || dr.count_min < 0 || dr.count_max < dr.count_min || dr.count_max < 1 ||
                        dr.chance < 0.0f || dr.chance > 1.0f)
                        throw std::runtime_error(k.id + ": a drop names an item, 0 <= count min <= max, max >= 1, chance 0..1");
                    k.drops.push_back(dr);
                }
            }
            if (e.has("gore")) {
                const jsonlite::Value& g = e.at("gore");
                if (g.has("blood")) k.gore.blood = g.string("blood");
                if (g.has("mist")) k.gore.mist = g.string("mist");
                if (g.has("bits")) k.gore.bits = g.string("bits");
                if (g.has("amount")) k.gore.amount = float(g.number("amount"));
                if (g.has("splat")) parse_rgb(g.string("splat"), k.gore.splat_colour, k.id + " gore splat");
                if (k.gore.amount < 0.0f || k.gore.amount > 10.0f)
                    throw std::runtime_error(k.id + ": gore amount 0..10");
                if (g.has("chunks")) {
                    for (const jsonlite::Value& c : g.array("chunks")) {
                        CreatureKind::Gore::Chunk ch;
                        // A closed vocabulary: a typo would otherwise draw a
                        // bone as meat and nothing would say so.
                        const std::string sh = c.has("shape") ? c.string("shape") : std::string("meat");
                        if (sh == "meat") ch.shape = 0;
                        else if (sh == "bone") ch.shape = 1;
                        else if (sh == "fleece") ch.shape = 2;
                        else throw std::runtime_error(k.id + ": a gore chunk's shape '" + sh + "' is not meat, bone or fleece");
                        if (c.has("colour")) parse_rgb(c.string("colour"), ch.colour, k.id + " gore");
                        if (c.has("share")) ch.share = float(c.number("share"));
                        if (ch.share < 0.0f) throw std::runtime_error(k.id + ": a gore chunk's share >= 0");
                        k.gore.chunks.push_back(ch);
                    }
                }
            }
            if (k.health <= 0.0f || k.hear_range_m < 0.0f || k.view_range_m < 0.0f || k.dark_gain < 0.0f)
                throw std::runtime_error(k.id + ": health > 0, ranges and dark_gain >= 0");
            kinds.push_back(k);
        }
        if (root.has("spawns")) {
            for (const jsonlite::Value& e : root.array("spawns")) {
                SpawnRule r;
                r.kind = find(e.string("kind"));
                if (r.kind < 0) throw std::runtime_error("spawn: no kind '" + e.string("kind") + "'");
                r.biome_name = e.string("biome");
                for (size_t b = 0; b < biomes.size(); ++b)
                    if (biomes[b].name == r.biome_name) r.biome = int(b);
                if (r.biome < 0) throw std::runtime_error("spawn: no biome '" + r.biome_name + "' in archetypes.json");
                auto num = [&](const char* key, float& v) { if (e.has(key)) v = float(e.number(key)); };
                auto inum = [&](const char* key, int& v) { if (e.has(key)) v = int(e.number(key)); };
                num("min_weight", r.min_weight);
                inum("max_per_zone", r.max_per_zone);
                inum("max_active", r.max_active);
                num("interval_h", r.interval_h);
                num("chance", r.chance);
                num("min_player_m", r.min_player_m);
                num("min_same_m", r.min_same_m);
                num("group_r", r.group_r);
                num("clear_of_trees_m", r.clear_of_trees_m);
                if (e.has("slope")) {
                    const jsonlite::Array& sl = e.array("slope");
                    if (sl.size() != 2) throw std::runtime_error("spawn slope is [min, max] rise over run");
                    r.slope_min = float(sl[0].num);
                    r.slope_max = float(sl[1].num);
                }
                if (r.group_r < 0.0f || r.clear_of_trees_m < 0.0f || r.slope_min < 0.0f || r.slope_max < r.slope_min)
                    throw std::runtime_error("spawn " + kinds[size_t(r.kind)].id +
                                             ": group_r and clear_of_trees_m >= 0, 0 <= slope min <= max");
                if (e.has("hours")) {
                    const jsonlite::Array& h = e.array("hours");
                    if (h.size() != 2) throw std::runtime_error("spawn hours is [from, to)");
                    r.hour_from = float(h[0].num);
                    r.hour_to = float(h[1].num);
                }
                if (e.has("group")) {
                    const jsonlite::Array& g = e.array("group");
                    if (g.size() != 2) throw std::runtime_error("spawn group is [min, max]");
                    r.group_min = int(g[0].num);
                    r.group_max = int(g[1].num);
                }
                if (r.interval_h <= 0.0f || r.chance < 0.0f || r.chance > 1.0f || r.max_per_zone < 0 ||
                    r.max_active < 0 || r.group_min < 1 || r.group_max < r.group_min)
                    throw std::runtime_error("spawn " + kinds[size_t(r.kind)].id +
                                             ": interval_h > 0, chance 0..1, caps >= 0, 1 <= group min <= max");
                spawns.push_back(r);
            }
        }
        // Homes, and the relations now every kind is known (ADR-017).
        for (size_t i = 0; i < kinds.size(); ++i) {
            CreatureKind& k = kinds[i];
            if (!k.home_name.empty()) {
                for (size_t b = 0; b < biomes.size(); ++b)
                    if (biomes[b].name == k.home_name) k.home = int(b);
                if (k.home < 0) throw std::runtime_error(k.id + ": home '" + k.home_name + "' is not a biome in archetypes.json");
            } else {
                for (const SpawnRule& r : spawns)
                    if (r.kind == int(i)) { k.home = r.biome; k.home_name = r.biome_name; break; }
            }
            auto resolve = [&](const std::vector<std::string>& v, CreatureKind::Relation& r, const char* what) {
                for (const std::string& n : v) {
                    if (n == "player") r.player = true;
                    else if (n == "foreign") r.foreign = true;
                    else if (n == "any") r.any = true;
                    else {
                        const int f = find(n);
                        if (f < 0) throw std::runtime_error(k.id + ": " + what + " names no kind '" + n + "'");
                        r.kinds.push_back(f);
                    }
                }
            };
            resolve(fear_names[i], k.fears, "fears");
            resolve(hunt_names[i], k.hunts, "hunts");
        }
    } catch (const std::exception& ex) {
        error = std::string(path) + ": " + ex.what();
        kinds.clear();
        spawns.clear();
        stars.clear();
        return false;
    }
    return true;
}

}  // namespace mobs
}  // namespace engine

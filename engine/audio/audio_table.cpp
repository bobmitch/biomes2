#include "engine/audio/audio_table.h"

#include "engine/player/stealth.h"
#include "worldgen/assign/json_lite.h"

#include <cstdio>
#include <set>
#include <stdexcept>

namespace engine {
namespace audio {

namespace {

bool file_exists(const std::string& p) {
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

const std::set<std::string>& known_keys() {
    static const std::set<std::string> k = {"id", "files", "db", "volume", "pitch", "min_m", "max_m",
                                            "cooldown_s", "voices", "bus", "spatial", "_note"};
    return k;
}

EventDef parse_event(const jsonlite::Value& v, const std::string& root) {
    if (v.type != jsonlite::Value::Obj) throw std::runtime_error("an event is not an object");
    for (const auto& kv : v.obj)
        if (!known_keys().count(kv.first)) throw std::runtime_error("unknown key '" + kv.first + "'");
    EventDef e;
    e.id = v.string("id");
    const std::string who = "event '" + e.id + "': ";
    for (const jsonlite::Value& f : v.array("files")) {
        if (f.type != jsonlite::Value::String) throw std::runtime_error(who + "a file is not a string");
        if (!file_exists(root + "/" + f.str)) throw std::runtime_error(who + "no file " + root + "/" + f.str);
        e.files.push_back(f.str);
    }
    if (e.files.empty()) throw std::runtime_error(who + "no files");
    auto num = [&](const char* k, float& out) { if (v.has(k)) out = float(v.number(k)); };
    num("db", e.db);
    num("volume", e.volume);
    num("min_m", e.min_m);
    num("max_m", e.max_m);
    num("cooldown_s", e.cooldown_s);
    if (v.has("voices")) e.voices = int(v.number("voices"));
    if (v.has("pitch")) {
        const jsonlite::Array& p = v.array("pitch");
        if (p.size() != 2 || p[0].type != jsonlite::Value::Number || p[1].type != jsonlite::Value::Number)
            throw std::runtime_error(who + "pitch is [lo, hi]");
        e.pitch_lo = float(p[0].num);
        e.pitch_hi = float(p[1].num);
    }
    if (v.has("bus")) {
        const std::string& b = v.string("bus");
        if (b == "world") e.bus = Bus::World;
        else if (b == "ambience") e.bus = Bus::Ambience;
        else if (b == "ui") e.bus = Bus::Ui;
        else throw std::runtime_error(who + "bus is world, ambience or ui, not '" + b + "'");
    }
    // The interface is never placed in the world.
    e.spatial = e.bus != Bus::Ui;
    if (v.has("spatial")) e.spatial = v.boolean("spatial");
    if (e.volume < 0.0f || e.volume > 4.0f) throw std::runtime_error(who + "volume is 0..4");
    if (!(e.pitch_lo > 0.1f && e.pitch_lo <= e.pitch_hi && e.pitch_hi < 4.0f))
        throw std::runtime_error(who + "pitch needs 0.1 < lo <= hi < 4");
    if (!(e.min_m > 0.0f && e.min_m < e.max_m)) throw std::runtime_error(who + "needs 0 < min_m < max_m");
    if (e.voices < 1 || e.voices > 32) throw std::runtime_error(who + "voices is 1..32");
    if (e.cooldown_s < 0.0f) throw std::runtime_error(who + "cooldown_s is not negative");
    if (e.db > 140.0f) throw std::runtime_error(who + "db over 140");
    return e;
}

LoopDef parse_loop(const jsonlite::Value& v, const std::string& root) {
    if (v.type != jsonlite::Value::Obj) throw std::runtime_error("a loop is not an object");
    LoopDef l;
    l.id = v.string("id");
    const std::string who = "loop '" + l.id + "': ";
    for (const auto& kv : v.obj)
        if (kv.first != "id" && kv.first != "file" && kv.first != "volume" && kv.first != "fade_s" && kv.first != "placed" && kv.first != "_note")
            throw std::runtime_error(who + "unknown key '" + kv.first + "'");
    l.file = v.string("file");
    if (!file_exists(root + "/" + l.file)) throw std::runtime_error(who + "no file " + root + "/" + l.file);
    if (v.has("volume")) l.volume = float(v.number("volume"));
    if (v.has("placed")) l.placed = v.boolean("placed");
    if (v.has("fade_s")) l.fade_s = float(v.number("fade_s"));
    if (l.volume < 0.0f || l.volume > 16.0f) throw std::runtime_error(who + "volume is 0..16");
    if (l.fade_s < 0.0f || l.fade_s > 10.0f) throw std::runtime_error(who + "fade_s is 0..10");
    return l;
}

}  // namespace

bool AudioTable::load(const std::string& path, const std::string& root, std::string& err) {
    try {
        const jsonlite::Value doc = jsonlite::parse_file(path);
        std::vector<EventDef> ev;
        std::set<std::string> ids;
        for (const jsonlite::Value& v : doc.array("events")) {
            // A row with only a note is a comment, as in the rocks' kinds.
            if (v.type == jsonlite::Value::Obj && !v.has("id") && v.has("_note")) continue;
            EventDef e = parse_event(v, root);
            if (!ids.insert(e.id).second) throw std::runtime_error("event '" + e.id + "' twice");
            ev.push_back(std::move(e));
        }
        // What stealth reads must be here and must say how loud it is.
        const char* need[] = {kStealthEvents.jump, kStealthEvents.land, kStealthEvents.swing,
                              kStealthEvents.punch, kStealthEvents.dig};
        for (const char* n : need) {
            bool found = false;
            for (const EventDef& e : ev)
                if (e.id == n) {
                    found = true;
                    if (e.db < 0.0f) throw std::runtime_error(std::string("event '") + n + "' needs a db: stealth reads it");
                }
            if (!found) throw std::runtime_error(std::string("no event '") + n + "': stealth reads it");
        }
        std::vector<LoopDef> lo;
        if (doc.has("loops"))
            for (const jsonlite::Value& v : doc.array("loops")) {
                if (v.type == jsonlite::Value::Obj && !v.has("id") && v.has("_note")) continue;
                LoopDef l = parse_loop(v, root);
                for (const LoopDef& o : lo)
                    if (o.id == l.id) throw std::runtime_error("loop '" + l.id + "' twice");
                lo.push_back(std::move(l));
            }
        float wind = 1.0f, surf = 1.0f;
        if (doc.has("synth")) {
            const jsonlite::Value& s = doc.at("synth");
            if (s.type != jsonlite::Value::Obj) throw std::runtime_error("synth is not an object");
            for (const auto& kv : s.obj) {
                if (kv.first == "_note") continue;
                if (kv.first != "wind" && kv.first != "surf") throw std::runtime_error("synth: unknown key '" + kv.first + "'");
                const float n = float(s.number(kv.first));
                if (n < 0.0f || n > 4.0f) throw std::runtime_error("synth: " + kv.first + " is 0..4");
                (kv.first == "wind" ? wind : surf) = n;
            }
        }
        events = std::move(ev);
        loops = std::move(lo);
        wind_volume = wind;
        surf_volume = surf;
        root_ = root;
        return true;
    } catch (const std::exception& e) {
        err = path + ": " + e.what();
        return false;
    }
}

int AudioTable::find(const std::string& id) const {
    for (size_t i = 0; i < events.size(); ++i)
        if (events[i].id == id) return int(i);
    return -1;
}

int AudioTable::find_loop(const std::string& id) const {
    for (size_t i = 0; i < loops.size(); ++i)
        if (loops[i].id == id) return int(i);
    return -1;
}

bool load_soundscapes(const AudioTable& t, const std::string& archetypes, std::vector<int>& out, std::string& err) {
    try {
        const jsonlite::Value root = jsonlite::parse_file(archetypes);
        std::vector<int> per;
        for (const jsonlite::Value& b : root.array("biomes")) {
            int loop = -1;
            if (b.has("soundscape")) {
                loop = t.find_loop(b.string("soundscape"));
                if (loop >= 0 && t.loops[size_t(loop)].placed) throw std::runtime_error("soundscape '" + b.string("soundscape") + "' is a placed loop");
                if (loop < 0) throw std::runtime_error("soundscape '" + b.string("soundscape") + "' is no loop in audio.json");
            }
            per.push_back(loop);
        }
        out = std::move(per);
        return true;
    } catch (const std::exception& e) {
        err = archetypes + ": " + e.what();
        return false;
    }
}

void apply_to_stealth(const AudioTable& t, player::StealthTuning& s) {
    auto db = [&](const char* id, float& out) {
        const int i = t.find(id);
        if (i >= 0 && t[i].db >= 0.0f) out = t[i].db;
    };
    db(kStealthEvents.jump, s.jump_db);
    db(kStealthEvents.land, s.land_db);
    db(kStealthEvents.swing, s.axe_db);
    db(kStealthEvents.punch, s.punch_db);
    db(kStealthEvents.dig, s.dig_db);
}

}  // namespace audio
}  // namespace engine

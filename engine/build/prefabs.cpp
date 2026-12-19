#include "engine/build/prefabs.h"

#include "engine/build/piece_table.h"
#include "worldgen/assign/json_lite.h"

#include <stdexcept>

namespace engine {
namespace build {

namespace {
void read3(const jsonlite::Value& v, float out[3], const std::string& what) {
    if (v.type != jsonlite::Value::Arr || v.arr.size() != 3)
        throw std::runtime_error(what + " is [x, y, z]");
    for (int k = 0; k < 3; ++k) {
        if (v.arr[size_t(k)].type != jsonlite::Value::Number) throw std::runtime_error(what + " is [x, y, z]");
        out[k] = float(v.arr[size_t(k)].num);
    }
}
}  // namespace

bool PrefabTable::load(const char* path, const PieceTable& pieces, std::string& error) {
    clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.type != jsonlite::Value::Obj) throw std::runtime_error("not an object");
        const jsonlite::Value& pv = root.at("prefabs");
        if (pv.type != jsonlite::Value::Obj) throw std::runtime_error("'prefabs' is an object keyed by id");
        for (const auto& e : pv.obj) {
            if (!e.first.empty() && e.first[0] == '_') continue;
            const jsonlite::Value& r = e.second;
            if (r.type != jsonlite::Value::Obj) throw std::runtime_error(e.first + ": a prefab is an object");
            Prefab p;
            p.id = e.first;
            for (const jsonlite::Value& q : r.array("pieces")) {
                if (q.type != jsonlite::Value::Obj) throw std::runtime_error(p.id + ": a piece is an object");
                if (q.has("_note")) continue;
                PrefabPiece pp;
                pp.piece = q.string("piece");
                pp.type = pieces.find(pp.piece);
                if (pp.type < 0) throw std::runtime_error(p.id + ": pieces.json has no piece '" + pp.piece + "'");
                read3(q.at("at"), pp.at, p.id + ": " + pp.piece + ".at");
                if (q.has("yaw")) pp.yaw_deg = float(q.number("yaw"));
                if (q.has("ground")) pp.ground = q.boolean("ground");
                p.pieces.push_back(pp);
            }
            if (p.pieces.empty()) throw std::runtime_error(p.id + ": no pieces");
            if (r.has("marks")) {
                const jsonlite::Value& mv = r.at("marks");
                if (mv.type != jsonlite::Value::Obj) throw std::runtime_error(p.id + ": marks is an object");
                for (const auto& m : mv.obj) {
                    if (!m.first.empty() && m.first[0] == '_') continue;
                    float a[3];
                    read3(m.second, a, p.id + ": mark " + m.first);
                    p.marks[m.first] = std::vector<float>(a, a + 3);
                }
            }
            rows_.push_back(p);
        }
    } catch (const std::exception& ex) {
        clear();
        error = std::string(path) + ": " + ex.what();
        return false;
    }
    return true;
}

const Prefab* PrefabTable::find(const std::string& id) const {
    for (const Prefab& p : rows_)
        if (p.id == id) return &p;
    return nullptr;
}

}  // namespace build
}  // namespace engine

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/build/prefab_table.h"
#include "engine/build/piece_table.h"
#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace engine {
namespace build {

namespace {

// THE MODULE. Every prefab is laid out on the 2 m wall and 2 m floor, which
// is the lattice the placement solver already works in -- so a prefab's
// pieces land exactly where a player building the same thing by hand would
// put them, and a wall added to one afterwards snaps to it.
const float kModule = 2.0f;
// A storey is two courses of wall: 2.00 m foot to foot each (a floor slab
// contributes nothing to the lattice, which is what the zero-thickness
// skeleton is for), so 4 m a storey.
const float kCourse = 2.0f;
const int kCoursesPerStorey = 2;
// A deck sits a plate's thickness over the course below it, as a hand-built
// one does: the wall's own foot is at the deck's plane.
const float kDeckLift = 0.12f;

void yaw_quat(float deg, float out[4]) {
    const float r = deg * 3.14159265358979f / 180.0f;
    out[0] = 0.0f;
    out[1] = std::sin(r * 0.5f);
    out[2] = 0.0f;
    out[3] = std::cos(r * 0.5f);
}

// Compose two yaws: a prefab is laid out in its own frame and then turned
// whole, so each piece's pose is the layout's yaw plus the prefab's.
void yaw_add(float a_deg, float b_deg, float out[4]) { yaw_quat(a_deg + b_deg, out); }

// A point in the prefab's own frame, turned by the prefab's yaw and offset
// to where it stands.
void place_at(const float at[3], float yaw_deg, float lx, float ly, float lz, float out[3]) {
    const float r = yaw_deg * 3.14159265358979f / 180.0f;
    const float c = std::cos(r), s = std::sin(r);
    // The same convention piece_dir uses for a yaw about +y.
    out[0] = at[0] + lx * c + lz * s;
    out[1] = at[1] + ly;
    out[2] = at[2] - lx * s + lz * c;
}

}  // namespace

int PrefabTable::find(const std::string& id) const {
    for (size_t i = 0; i < defs_.size(); ++i)
        if (defs_[i].id == id) return int(i);
    return -1;
}

bool PrefabTable::load(const char* path, const PieceTable& pieces, std::string& error) {
    loaded_ = false;
    defs_.clear();
    {
        // NOT AN ERROR IF THERE IS NO FILE. The prefabs are a debug tool; a
        // checkout without them plays exactly as it did before they
        // existed, and the build menu simply has no Debug tab.
        std::FILE* probe = std::fopen(path, "rb");
        if (!probe) { error.clear(); return true; }
        std::fclose(probe);
    }
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        const jsonlite::Array& list = root.array("prefabs");
        for (size_t i = 0; i < list.size(); ++i) {
            const jsonlite::Value& e = list[i];
            PrefabDef d;
            d.id = e.string("id");
            d.name = e.has("name") ? e.string("name") : d.id;
            if (e.has("description")) d.description = e.string("description");
            if (e.has("category")) d.category = e.string("category");
            if (e.has("w")) d.w = float(e.number("w"));
            if (e.has("d")) d.d = float(e.number("d"));
            if (e.has("storeys")) d.storeys = int(e.number("storeys"));
            if (e.has("floors")) d.floors = e.boolean("floors");
            if (e.has("roof")) d.roof = e.boolean("roof");
            if (e.has("door")) d.door = e.boolean("door");
            if (e.has("wall")) d.wall = e.string("wall");
            if (e.has("floor")) d.floor = e.string("floor");
            // REFUSED, NOT CLAMPED, as this layer's loaders are (ADR-010
            // decision 12): a prefab that quietly became a different size
            // or quietly lost its walls would be a performance subject
            // nobody could reason about.
            if (d.storeys < 1 || d.storeys > 64)
                throw std::runtime_error("prefab " + d.id + ": storeys must be 1..64");
            if (d.w < kModule - 0.01f || d.d < kModule - 0.01f)
                throw std::runtime_error("prefab " + d.id + ": at least one module (2 m) each way");
            if (d.w > 200.0f || d.d > 200.0f)
                throw std::runtime_error("prefab " + d.id + ": over 200 m across");
            if (pieces.find(d.wall) < 0)
                throw std::runtime_error("prefab " + d.id + ": no piece '" + d.wall + "'");
            if (pieces.find(d.floor) < 0)
                throw std::runtime_error("prefab " + d.id + ": no piece '" + d.floor + "'");
            for (size_t k = 0; k < defs_.size(); ++k)
                if (defs_[k].id == d.id)
                    throw std::runtime_error("prefab " + d.id + ": two rows share an id");
            defs_.push_back(d);
        }
    } catch (const std::exception& ex) {
        error = std::string("prefabs: ") + ex.what();
        defs_.clear();
        return false;
    }
    loaded_ = true;
    return true;
}

// THE LAYOUT. Walls round the perimeter, a deck at each storey, and a deck
// on top if it is roofed -- the same thing --leak-test's hut and hall are,
// which is what makes a prefab a fair performance subject rather than a
// shape nothing else in the engine has seen.
size_t PrefabTable::build(int i, const PieceTable& pieces, const float at[3], float yaw,
                          std::vector<PrefabPiece>& out) const {
    out.clear();
    if (i < 0 || i >= size()) return 0;
    const PrefabDef& d = defs_[size_t(i)];
    const int tw = pieces.find(d.wall), tf = pieces.find(d.floor);
    if (tw < 0 || tf < 0) return 0;
    // How many modules each way, at least one, and the footprint that
    // really results -- the row's metres are what someone asked for and
    // the module is what the lattice can give.
    const int nx = (std::max)(1, int(d.w / kModule + 0.5f));
    const int nz = (std::max)(1, int(d.d / kModule + 0.5f));
    const float hx = 0.5f * float(nx) * kModule;
    const float hz = 0.5f * float(nz) * kModule;
    const int courses = d.storeys * kCoursesPerStorey;

    // THE DECKS. One at the foot of each storey when `floors` is set, and
    // one closing the top when `roof` is. The ground-level deck is laid
    // too: a room with no floor reads as open sky underfoot to the surface
    // cache (CLAUDE.md: the floorless room measured 1.3x where a floored
    // one measures 10,480x), so leaving it out would make the subject
    // unrepresentative of what anyone builds.
    for (int s = 0; s <= d.storeys; ++s) {
        const bool top = s == d.storeys;
        if (top ? !d.roof : !d.floors) continue;
        const float y = float(s) * float(kCoursesPerStorey) * kCourse;
        for (int zz = 0; zz < nz; ++zz)
            for (int xx = 0; xx < nx; ++xx) {
                PrefabPiece p;
                p.type = tf;
                const float lx = -hx + (float(xx) + 0.5f) * kModule;
                const float lz = -hz + (float(zz) + 0.5f) * kModule;
                place_at(at, yaw, lx, y, lz, p.pos);
                yaw_add(0.0f, yaw, p.rot);
                out.push_back(p);
            }
    }

    // THE WALLS, course by course round the perimeter. A corner module
    // belongs to one side only, or two walls would be driven through each
    // other at every corner -- allowed (a zero-thickness skeleton makes
    // every ordinary join interpenetrate) but twice the pieces for nothing.
    // WHERE THE DOORWAY IS: the middle module of the -z side, at the
    // ground course only, so a 2 x 2 hole is left in a 2 m high wall --
    // which is the doorway --leak-test opens in its own hut.
    const int door_at = d.door ? nx / 2 : -1;
    for (int c = 0; c < courses; ++c) {
        const float y = kDeckLift + float(c) * kCourse;
        for (int xx = 0; xx < nx; ++xx) {
            const float lx = -hx + (float(xx) + 0.5f) * kModule;
            if (c == 0 && xx == door_at) {
                // The far side still gets its wall: only one way in.
                PrefabPiece b0;
                b0.type = tw;
                place_at(at, yaw, lx, y, hz, b0.pos);
                yaw_add(0.0f, yaw, b0.rot);
                out.push_back(b0);
                continue;
            }
            PrefabPiece a;
            a.type = tw;
            place_at(at, yaw, lx, y, -hz, a.pos);
            yaw_add(0.0f, yaw, a.rot);
            out.push_back(a);
            PrefabPiece b = a;
            place_at(at, yaw, lx, y, hz, b.pos);
            out.push_back(b);
        }
        for (int zz = 0; zz < nz; ++zz) {
            const float lz = -hz + (float(zz) + 0.5f) * kModule;
            PrefabPiece a;
            a.type = tw;
            place_at(at, yaw, -hx, y, lz, a.pos);
            yaw_add(90.0f, yaw, a.rot);
            out.push_back(a);
            PrefabPiece b = a;
            place_at(at, yaw, hx, y, lz, b.pos);
            out.push_back(b);
        }
    }
    return out.size();
}

size_t PrefabTable::count(int i, const PieceTable& pieces) const {
    if (i < 0 || i >= size()) return 0;
    const PrefabDef& d = defs_[size_t(i)];
    if (pieces.find(d.wall) < 0 || pieces.find(d.floor) < 0) return 0;
    const int nx = (std::max)(1, int(d.w / kModule + 0.5f));
    const int nz = (std::max)(1, int(d.d / kModule + 0.5f));
    size_t decks = 0;
    if (d.floors) decks += size_t(d.storeys);
    if (d.roof) ++decks;
    return decks * size_t(nx) * size_t(nz) +
           size_t(d.storeys * kCoursesPerStorey) * 2u * size_t(nx + nz) -
           (d.door ? 1u : 0u);   // the doorway's own module
}

}  // namespace build
}  // namespace engine

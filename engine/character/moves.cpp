#include "engine/character/moves.h"
#include "worldgen/assign/json_lite.h"

#include <cmath>
#include <stdexcept>

namespace engine {

namespace {

struct Chan { const char* name; int n; float most; };
// How large a value may be: metres, or degrees.
const Chan kChan[kMvChannels] = {
    {"hand", 3, 1.5f},     {"elbow", 3, 10.0f},     {"point", 3, 10.0f},  {"thumb", 3, 10.0f}, {"balance", 1, 1.0f},
    {"shoulder", 2, 45.0f}, {"twist", 1, 90.0f},    {"lean", 1, 60.0f},   {"side", 1, 45.0f},  {"hips", 1, 60.0f},
    {"off_hand", 3, 1.5f}, {"off_elbow", 3, 10.0f}, {"pelvis", 3, 0.6f},  {"foot_l", 3, 1.2f}, {"foot_r", 3, 1.2f},
    {"heel_l", 1, 80.0f},  {"heel_r", 1, 80.0f},    {"travel", 1, 2.0f}};

void parse_track(const jsonlite::Value& v, const std::string& who, int c, MoveTrack& out) {
    out = MoveTrack();
    if (v.type == jsonlite::Value::Null) return;     // `like`, less this one
    if (v.type != jsonlite::Value::Arr || v.arr.empty()) throw std::runtime_error(who + ": a track is a list of [u, ...] keys");
    out.n = kChan[c].n;
    for (const jsonlite::Value& k : v.arr) {
        if (k.type != jsonlite::Value::Arr || int(k.arr.size()) != out.n + 1)
            throw std::runtime_error(who + ": a key is [u" + std::string(out.n > 1 ? ", ..." : ", value") + "], " +
                                     std::to_string(out.n + 1) + " numbers");
        for (const jsonlite::Value& x : k.arr)
            if (x.type != jsonlite::Value::Number) throw std::runtime_error(who + ": a key holds numbers");
        const float u = float(k.arr[0].num);
        if (u < -1.0f || u > 1.0f || (!out.t.empty() && u <= out.t.back()))
            throw std::runtime_error(who + ": keys run forwards, u -1 to 1");
        out.t.push_back(u);
        for (int i = 0; i < out.n; ++i) {
            const float x = float(k.arr[size_t(i) + 1].num);
            if (std::fabs(x) > kChan[c].most) throw std::runtime_error(who + ": a value is out of range");
            out.v.push_back(x);
        }
    }
}

}  // namespace

const char* move_channel_name(int c) { return c >= 0 && c < kMvChannels ? kChan[c].name : ""; }

void MoveTrack::eval(float u, float* out) const {
    if (n <= 0) return;
    const size_t m = t.size();
    size_t i = 0;
    while (i + 1 < m && t[i + 1] <= u) ++i;
    if (u <= t[0] || i + 1 >= m) {
        const size_t k = u <= t[0] ? 0 : m - 1;
        for (int a = 0; a < n; ++a) out[a] = v[k * size_t(n) + size_t(a)];
        return;
    }
    const float h = t[i + 1] - t[i], x = (u - t[i]) / h;
    for (int a = 0; a < n; ++a) {
        auto val = [&](size_t k) { return v[k * size_t(n) + size_t(a)]; };
        const float d = (val(i + 1) - val(i)) / h;
        // Fritsch-Carlson: the harmonic mean of the slopes either side, zero
        // at a turning point and at the ends.
        auto slope = [&](size_t k) {
            if (k == 0 || k + 1 >= m) return 0.0f;
            const float h0 = t[k] - t[k - 1], h1 = t[k + 1] - t[k];
            const float d0 = (val(k) - val(k - 1)) / h0, d1 = (val(k + 1) - val(k)) / h1;
            if (d0 * d1 <= 0.0f) return 0.0f;
            const float w0 = 2.0f * h1 + h0, w1 = h1 + 2.0f * h0;
            return (w0 + w1) / (w0 / d0 + w1 / d1);
        };
        const float m0 = slope(i), m1 = slope(i + 1);
        const float c2 = 3.0f * d - 2.0f * m0 - m1, c3 = m0 + m1 - 2.0f * d;
        out[a] = val(i) + h * x * (m0 + x * (c2 + x * c3));
    }
}

bool MoveTable::load(const std::string& path, std::string& error) {
    moves.clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        for (const jsonlite::Value& r : root.array("moves")) {
            if (r.type != jsonlite::Value::Obj) throw std::runtime_error("a move is an object");
            Move m;
            const std::string id = r.string("id");
            if (find(id)) throw std::runtime_error("two moves are called '" + id + "'");
            if (r.has("like")) {
                const Move* o = find(r.string("like"));
                if (!o) throw std::runtime_error(id + ": like '" + r.string("like") + "', which is not above it");
                m = *o;
            }
            m.id = id;
            for (const auto& kv : r.obj) {
                const std::string& k = kv.first;
                if (k == "id" || k == "like" || k == "tracks" || (!k.empty() && k[0] == '_')) continue;
                if (k == "drawn") m.drawn = float(r.number("drawn"));
                else throw std::runtime_error(id + ": unknown key '" + k + "'");
            }
            if (m.drawn <= -1.0f || m.drawn >= 0.0f) throw std::runtime_error(id + ": drawn is between -1 and 0");
            if (r.has("tracks"))
                for (const auto& kv : r.at("tracks").obj) {
                    if (!kv.first.empty() && kv.first[0] == '_') continue;
                    int c = 0;
                    while (c < kMvChannels && kv.first != kChan[c].name) ++c;
                    if (c == kMvChannels) throw std::runtime_error(id + ": unknown track '" + kv.first + "'");
                    parse_track(kv.second, id + "." + kv.first, c, m.track[c]);
                }
            if (!m.track[kMvHand].has()) throw std::runtime_error(id + ": a move needs a hand track");
            moves.push_back(m);
        }
    } catch (const std::exception& e) {
        error = path + ": " + e.what();
        moves.clear();
        return false;
    }
    return true;
}

const Move* MoveTable::find(const std::string& id) const {
    for (const Move& m : moves) if (m.id == id) return &m;
    return nullptr;
}

}  // namespace engine

#include "engine/rocks/mining.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {
uint64_t mix64(uint64_t x) {
    x ^= x >> 33; x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}
}  // namespace

float Mining::node_health(const RockKindLook& k, float size) {
    const float m = k.mean_size > 0.0f ? k.mean_size : 1.0f;
    const float a = (size / m) * (size / m);
    return std::max(1.0f, k.health * a);
}

int Mining::node_chunks(const RockKindLook& k, float size) {
    const float m = k.mean_size > 0.0f ? k.mean_size : 1.0f;
    const float a = (size / m) * (size / m);
    return std::max(1, std::min(16, int(std::lround(float(k.chunks) * a))));
}

int Mining::chunk_yield(const RockKindLook& k, uint64_t id, int c) {
    const int span = k.yield_max - k.yield_min + 1;
    if (span <= 1) return k.yield_min;
    const uint64_t h = mix64(id ^ (0x9E3779B97F4A7C15ull * uint64_t(c + 1)));
    return k.yield_min + int(h % uint64_t(span));
}

Mining::Strike Mining::strike(uint64_t id, float health, int chunks, float damage) {
    Strike s;
    if (health <= 0.0f || chunks < 1) { s.gone = true; s.left = 0.0f; return s; }
    Node& nd = taken_[id];
    touched_.note(id);
    float& t = nd.taken;
    const float per = health / float(chunks);
    // Chunks are counted from the damage taken, so a blow that crosses two
    // thresholds breaks two, and a reload mid-node resumes exactly.
    const int before = std::min(chunks, int(std::floor(t / per + 1e-4f)));
    t = std::min(health, t + std::max(0.0f, damage));
    const int after = t >= health ? chunks : std::min(chunks, int(std::floor(t / per + 1e-4f)));
    s.broken_from = before;
    s.broken_to = after;
    s.left = std::max(0.0f, 1.0f - t / health);
    s.gone = after >= chunks && before < chunks;
    if (after >= chunks) s.left = 0.0f;
    nd.left = s.left;
    return s;
}

// MINED001, the field id, a count, then (id, damage taken, share left).
bool Mining::save(const char* path, uint32_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    const char magic[8] = {'M', 'I', 'N', 'E', 'D', '0', '0', '1'};
    const uint32_t n = uint32_t(taken_.size());
    bool ok = std::fwrite(magic, 1, 8, f) == 8 && std::fwrite(&field_id, 4, 1, f) == 1 &&
              std::fwrite(&n, 4, 1, f) == 1;
    for (const auto& kv : taken_) {
        if (!ok) break;
        ok = std::fwrite(&kv.first, 8, 1, f) == 1 && std::fwrite(&kv.second.taken, 4, 1, f) == 1 &&
             std::fwrite(&kv.second.left, 4, 1, f) == 1;
    }
    std::fclose(f);
    if (!ok) error = std::string("short write to ") + path;
    return ok;
}

bool Mining::load(const char* path, uint32_t field_id, std::string& error, bool& mismatch) {
    mismatch = false;
    FILE* f = std::fopen(path, "rb");
    if (!f) { clear(); return true; }   // nothing mined in this world yet
    char magic[8] = {};
    uint32_t fid = 0, n = 0;
    bool ok = std::fread(magic, 1, 8, f) == 8 && std::memcmp(magic, "MINED001", 8) == 0 &&
              std::fread(&fid, 4, 1, f) == 1 && std::fread(&n, 4, 1, f) == 1;
    if (ok && fid != field_id) {
        std::fclose(f);
        mismatch = true;
        error = std::string(path) + " belongs to another world";
        return false;
    }
    std::unordered_map<uint64_t, Node> got;
    for (uint32_t i = 0; ok && i < n; ++i) {
        uint64_t id = 0;
        Node nd;
        ok = std::fread(&id, 8, 1, f) == 1 && std::fread(&nd.taken, 4, 1, f) == 1 &&
             std::fread(&nd.left, 4, 1, f) == 1;
        if (ok) got[id] = nd;
    }
    std::fclose(f);
    if (!ok) { error = std::string("cannot read ") + path; return false; }
    taken_.swap(got);
    touched_.everything();
    return true;
}

}  // namespace engine

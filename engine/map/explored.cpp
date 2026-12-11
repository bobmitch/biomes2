#include "engine/map/explored.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {
namespace map {

namespace {
const uint32_t kMagic = 0x4D505845u;   // "EXPM"
const uint32_t kFormat = 1u;
}  // namespace

void ExploredMask::init(int size, float extent) {
    n_ = size;
    extent_ = extent;
    v_.assign(size_t(n_) * n_, 0);
    dirty(0, 0, n_, n_);
}

void ExploredMask::clear() {
    std::fill(v_.begin(), v_.end(), uint8_t(0));
    dirty(0, 0, n_, n_);
}

void ExploredMask::fill() {
    std::fill(v_.begin(), v_.end(), uint8_t(255));
    dirty(0, 0, n_, n_);
}

void ExploredMask::dirty(int i0, int j0, int i1, int j1) {
    if (!dirty_) {
        d0i_ = i0; d0j_ = j0; d1i_ = i1; d1j_ = j1;
        dirty_ = true;
        return;
    }
    d0i_ = std::min(d0i_, i0);
    d0j_ = std::min(d0j_, j0);
    d1i_ = std::max(d1i_, i1);
    d1j_ = std::max(d1j_, j1);
}

bool ExploredMask::take_dirty(int& i0, int& j0, int& i1, int& j1) {
    if (!dirty_) return false;
    i0 = d0i_; j0 = d0j_; i1 = d1i_; j1 = d1j_;
    dirty_ = false;
    return true;
}

bool ExploredMask::reveal(float x, float z, float radius, float fade) {
    if (n_ <= 0) return false;
    const float texel = extent_ / float(n_);
    const float reach = radius + 0.5f * fade;
    // Texel (i, j)'s centre is at -extent/2 + (i + 0.5) * texel.
    const int i0 = std::max(0, int(std::floor((x - reach) / texel + 0.5f * n_ - 0.5f)));
    const int i1 = std::min(n_, int(std::ceil((x + reach) / texel + 0.5f * n_ - 0.5f)) + 1);
    const int j0 = std::max(0, int(std::floor((z - reach) / texel + 0.5f * n_ - 0.5f)));
    const int j1 = std::min(n_, int(std::ceil((z + reach) / texel + 0.5f * n_ - 0.5f)) + 1);
    if (i0 >= i1 || j0 >= j1) return false;
    const float inv_fade = fade > 0.0f ? 1.0f / fade : 1e6f;
    bool any = false;
    int ri0 = n_, rj0 = n_, ri1 = 0, rj1 = 0;
    for (int j = j0; j < j1; ++j) {
        const float tz = -0.5f * extent_ + (float(j) + 0.5f) * texel - z;
        for (int i = i0; i < i1; ++i) {
            const float tx = -0.5f * extent_ + (float(i) + 0.5f) * texel - x;
            const float d = std::sqrt(tx * tx + tz * tz);
            const float s = std::clamp((reach - d) * inv_fade, 0.0f, 1.0f);
            const uint8_t b = uint8_t(s * 255.0f + 0.5f);
            uint8_t& t = v_[size_t(j) * n_ + i];
            if (b > t) {
                t = b;
                any = true;
                ri0 = std::min(ri0, i); ri1 = std::max(ri1, i + 1);
                rj0 = std::min(rj0, j); rj1 = std::max(rj1, j + 1);
            }
        }
    }
    if (any) dirty(ri0, rj0, ri1, rj1);
    return any;
}

float ExploredMask::at(float x, float z) const {
    if (n_ <= 0) return 0.0f;
    const int i = int(std::floor((x / extent_ + 0.5f) * n_));
    const int j = int(std::floor((z / extent_ + 0.5f) * n_));
    if (i < 0 || j < 0 || i >= n_ || j >= n_) return 0.0f;
    return float(v_[size_t(j) * n_ + i]) / 255.0f;
}

double ExploredMask::seen_share(float disc_radius) const {
    if (n_ <= 0) return 0.0;
    const float texel = extent_ / float(n_);
    size_t in = 0, seen = 0;
    for (int j = 0; j < n_; ++j) {
        const float z = -0.5f * extent_ + (float(j) + 0.5f) * texel;
        for (int i = 0; i < n_; ++i) {
            const float x = -0.5f * extent_ + (float(i) + 0.5f) * texel;
            if (x * x + z * z > disc_radius * disc_radius) continue;
            ++in;
            if (v_[size_t(j) * n_ + i] > 0) ++seen;
        }
    }
    return in ? double(seen) / double(in) : 0.0;
}

std::string ExploredMask::file_for(const std::string& dir, uint32_t field_id) {
    char name[32];
    std::snprintf(name, sizeof name, "/%08x.bin", field_id);
    return dir + name;
}

// Run-length: (count u32, value u8) pairs over the whole grid, row-major.
bool ExploredMask::save(const std::string& dir, uint32_t field_id, std::string& error) const {
    const std::string path = file_for(dir, field_id);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        error = "cannot write " + path;
        return false;
    }
    const uint32_t head[5] = {kMagic, kFormat, field_id, uint32_t(n_), 0u};
    float ext = extent_;
    std::fwrite(head, 4, 5, f);
    std::fwrite(&ext, 4, 1, f);
    size_t k = 0;
    const size_t total = v_.size();
    while (k < total) {
        const uint8_t val = v_[k];
        size_t run = 1;
        while (k + run < total && v_[k + run] == val && run < 0xFFFFFFFFu) ++run;
        const uint32_t r = uint32_t(run);
        std::fwrite(&r, 4, 1, f);
        std::fwrite(&val, 1, 1, f);
        k += run;
    }
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) error = "short write to " + path;
    return ok;
}

bool ExploredMask::load(const std::string& dir, uint32_t field_id, std::string& error) {
    const std::string path = file_for(dir, field_id);
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        clear();   // a world this character has never been in
        return true;
    }
    uint32_t head[5] = {};
    float ext = 0.0f;
    bool ok = std::fread(head, 4, 5, f) == 5 && std::fread(&ext, 4, 1, f) == 1;
    if (!ok || head[0] != kMagic || head[1] != kFormat) {
        std::fclose(f);
        error = path + " is not an explored mask";
        return false;
    }
    if (head[2] != field_id || int(head[3]) != n_ || std::fabs(ext - extent_) > 0.5f) {
        std::fclose(f);
        error = path + " belongs to another world or another map size";
        return false;
    }
    std::vector<uint8_t> v(v_.size(), 0);
    size_t k = 0;
    while (k < v.size()) {
        uint32_t r = 0;
        uint8_t val = 0;
        if (std::fread(&r, 4, 1, f) != 1 || std::fread(&val, 1, 1, f) != 1 || r == 0 || k + r > v.size()) {
            ok = false;
            break;
        }
        std::memset(&v[k], val, r);
        k += r;
    }
    std::fclose(f);
    if (!ok) {
        error = path + " is truncated";
        return false;
    }
    v_.swap(v);
    dirty(0, 0, n_, n_);
    return true;
}

std::string explored_dir_for(const std::string& character_path) {
    std::string base = character_path;
    const size_t slash = base.find_last_of("/\\");
    const size_t dot = base.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) base = base.substr(0, dot);
    return base + ".explored";
}

}  // namespace map
}  // namespace engine

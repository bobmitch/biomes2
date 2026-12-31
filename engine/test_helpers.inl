namespace {

void write_bmp24(const char* path, int w, int h, const std::vector<uint8_t>& rgb) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return;
    const int row = (w * 3 + 3) & ~3;
    const uint32_t size = 54u + uint32_t(row * h);
    uint8_t hd[54] = {'B', 'M'};
    auto put32 = [&](int at, uint32_t v) { for (int k = 0; k < 4; ++k) hd[at + k] = uint8_t(v >> (8 * k)); };
    put32(2, size); put32(10, 54); put32(14, 40); put32(18, uint32_t(w)); put32(22, uint32_t(h));
    hd[26] = 1; hd[28] = 24;
    std::fwrite(hd, 1, 54, f);
    std::vector<uint8_t> line(size_t(row), 0);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t* c = &rgb[(size_t(y) * w + x) * 3];
            line[size_t(x) * 3] = c[2]; line[size_t(x) * 3 + 1] = c[1]; line[size_t(x) * 3 + 2] = c[0];
        }
        std::fwrite(line.data(), 1, line.size(), f);
    }
    std::fclose(f);
}

// Distance in plan from p to the segment a-b.
float plan_dist(const float p[3], const float a[3], const float b[3]) {
    const float sx = b[0] - a[0], sz = b[2] - a[2], l2 = sx * sx + sz * sz;
    float u = l2 > 1e-6f ? ((p[0] - a[0]) * sx + (p[2] - a[2]) * sz) / l2 : 0.0f;
    u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    const float dx = p[0] - (a[0] + sx * u), dz = p[2] - (a[2] + sz * u);
    return std::sqrt(dx * dx + dz * dz);
}

// Plan distance between segments p-q and a-b (sampled; fine for a check).
float seg_dist(const float p[3], const float q[3], const float a[3], const float b[3]) {
    float best = 1e30f;
    for (int i = 0; i <= 64; ++i) {
        const float u = float(i) / 64.0f;
        const float x[3] = {p[0] + (q[0] - p[0]) * u, 0.0f, p[2] + (q[2] - p[2]) * u};
        best = (std::min)(best, plan_dist(x, a, b));
    }
    return best;
}

}  // namespace

// For the tests that fell a tree.
// THE WAY A TREE LEANS, which is the way a cut one goes over
// (felling.cpp's topple_lean). False if it stands too straight to
// say.
bool tree_lean(const worldgen::TreeInstance& t, float& ux, float& uz) {
    float q[4];
    engine::tree_standing_rotation(t, q);
    // up rotated by q: v + 2w(q x v) + 2 q x (q x v), v = +y
    const float tx = -2.0f * q[2], tz = 2.0f * q[0];   // 2 (q x up)
    const float lx = q[3] * tx + q[1] * tz, lz = q[3] * tz - q[1] * tx;
    const float l = std::sqrt(lx * lx + lz * lz);
    if (l < 0.01f) return false;
    ux = lx / l; uz = lz / l;
    return true;
}
// THE WHOLE FALL CLEAR: no other trunk within `side` metres of the
// line it comes down along, over its height and a little more. A
// trunk in that corridor turns the falling tree aside or holds it up
// off the ground for good; crowns carry no collision.
bool fall_clear(const std::vector<worldgen::TreeInstance>& all, size_t self, float ux, float uz,
                     float length, float side) {
    for (size_t j = 0; j < all.size(); ++j) {
        if (j == self) continue;
        const float ex = all[j].x - all[self].x, ez = all[j].z - all[self].z;
        const float along = ex * ux + ez * uz;
        if (along < -1.0f || along > length + 2.0f) continue;
        if (std::fabs(-ex * uz + ez * ux) < side) return false;
    }
    return true;
}

namespace {
struct ProgressCheck {
    FILE* f;
    int fails = 0;
    void operator()(bool ok, const std::string& what) {
        std::fprintf(f, "  [%s] %s\n", ok ? "ok" : "FAIL", what.c_str());
        if (!ok) ++fails;
    }
};

std::string ws_text(const char* key) {
    const engine::progress::WorldState::Value* v = g_world_state.get(key);
    if (!v) return "(nil)";
    if (v->type == engine::progress::WorldState::Value::String) return v->str;
    if (v->type == engine::progress::WorldState::Value::Bool) return v->b ? "true" : "false";
    char b[64];
    std::snprintf(b, sizeof b, "%g", v->num);
    return b;
}

void write_text(const std::string& path, const std::string& text) {
    if (FILE* w = std::fopen(path.c_str(), "w")) {
        std::fputs(text.c_str(), w);
        std::fclose(w);
    }
}

std::string read_text(const std::string& path) {
    std::string out;
    if (FILE* r = std::fopen(path.c_str(), "r")) {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, r)) > 0) out.append(buf, n);
        std::fclose(r);
    }
    return out;
}

// Stand the player at (x, z) on the ground, looking up at the sky so the
// crosshair is on nothing a pick could take first.
void stand_at(float x, float z) {
    g_walk = true;
    g_feet[0] = x;
    g_feet[2] = z;
    g_feet[1] = g_world.ground_below(x, z, g_world.ground().height(x, z) + 30.0f);
    g_camera.x = x;
    g_camera.y = g_feet[1] + 1.6f;
    g_camera.z = z;
    g_camera.pitch = 1.4f;
}

const engine::progress::SiteInfo* nearest_site(const char* kind, float x, float z) {
    const engine::progress::SiteInfo* best = nullptr;
    float bd = 1e30f;
    for (const engine::progress::SiteInfo& s : g_site_info) {
        if (s.kind_name != kind) continue;
        const float d = (s.x - x) * (s.x - x) + (s.z - z) * (s.z - z);
        if (d < bd) { bd = d; best = &s; }
    }
    return best;
}

// Is the point `below` metres under the generated ground dug out (air)?
bool dug_at(float x, float z, float below) {
    const float y = g_world.ground().height(x, z) - below;
    return g_world.edited_density(x, y, z) <= 0.0f;
}

int item_count(const char* id) {
    const int it = g_items.find(id);
    return it < 0 ? -1 : g_surv.inventory().count_of(it);
}
}  // namespace

bool read_bmp24(const char* path, int& w, int& h, std::vector<uint8_t>& rgb) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    uint8_t hd[54];
    if (std::fread(hd, 1, 54, f) != 54 || hd[0] != 'B' || hd[1] != 'M' || hd[28] != 24) {
        std::fclose(f);
        return false;
    }
    auto get32 = [&](int at) { uint32_t v = 0; for (int k = 0; k < 4; ++k) v |= uint32_t(hd[at + k]) << (8 * k); return v; };
    const uint32_t off = get32(10);
    w = int(get32(18));
    const int32_t sh = int32_t(get32(22));
    h = sh < 0 ? -sh : sh;
    const int row = (w * 3 + 3) & ~3;
    rgb.assign(size_t(w) * h * 3, 0);
    std::fseek(f, long(off), SEEK_SET);
    std::vector<uint8_t> line(static_cast<size_t>(row), uint8_t(0));
    for (int r = 0; r < h; ++r) {
        if (std::fread(line.data(), 1, line.size(), f) != line.size()) break;
        const int y = sh < 0 ? r : h - 1 - r;
        for (int x = 0; x < w; ++x) {
            uint8_t* c = &rgb[(size_t(y) * w + x) * 3];
            c[0] = line[size_t(x) * 3 + 2]; c[1] = line[size_t(x) * 3 + 1]; c[2] = line[size_t(x) * 3];
        }
    }
    std::fclose(f);
    return true;
}

// Drop the character just above the real ground rather than at a literal
// height. The literal was the trivial field's: against the generated world
// it put the capsule 180 m in the air over one spot and inside a hill over
// another, and every measurement downstream was then of a long fall.
struct Spawn {
    static float above(float x, float z) {
        return g_world.ground().height(x, z) + 2.0f;
    }
};

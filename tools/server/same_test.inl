// THE SAME GROUND ON EVERY SYSTEM (docs/adr-036-multiplayer.md phase 6). The golden hashes pin
// what the generator places; this, the ground a server stands people and creatures on, dug and
// not, and the heights it judges by. A Linux server's guests are Windows' own, whose cards mesh
// the same field for themselves. Pinned on Windows; a tolerance of a few hundredths of a
// millimetre a corner, and it is said if every bit is the same. Included by server.cpp.
void same_test(const std::function<void(bool, const char*)>& check) {
    using namespace engine::server;
    std::string err;
    char line[400];
    engine::GameWorld w;
    if (!w.open(0, err, 1, 1)) { check(false, err.c_str()); return; }
    const engine::SeedGround& G = w.ground();
    const worldgen::SpawnPoint& s = G.world().spawn;
    struct Seen { double sum = 0.0, square = 0.0; long long n = 0; uint32_t bits = 2166136261u; };
    const auto add = [](Seen& q, float v) {
        q.sum += double(v);
        q.square += double(v) * double(v);
        ++q.n;
        uint32_t u;
        std::memcpy(&u, &v, 4);
        q.bits = (q.bits ^ u) * 16777619u;
    };
    Seen of[4];
    // Heights over the whole world, the field through a hillside, and tiles, plain and dug.
    for (int i = -40; i <= 40; ++i)
        for (int k = -40; k <= 40; ++k) add(of[0], G.height(float(i) * 253.0f, float(k) * 257.0f));
    for (int i = 0; i < 4000; ++i) {
        const float x = s.x + float((i * 37) % 900) - 450.0f, z = s.z + float((i * 61) % 900) - 450.0f;
        add(of[1], w.edited_density(x, G.height(x, z) + float(i % 13) - 6.0f, z));
    }
    const int tx = int(std::floor(s.x / kGroundTile)), tz = int(std::floor(s.z / kGroundTile));
    const auto tiles = [&](Seen& q, bool dug) {
        for (int i = 0; i < 12; ++i) {
            GroundInput in;
            in.tx = tx + (dug ? 0 : i * 7 - 40);
            in.tz = tz + (dug ? 0 : i * 5 - 30);
            if (dug) {
                const float lo[3] = {float(in.tx) * kGroundTile, -500.0f, float(in.tz) * kGroundTile}, hi[3] = {lo[0] + kGroundTile, 1500.0f, lo[2] + kGroundTile};
                std::vector<engine::BrickKey> keys;
                w.edits().bricks_in_box(lo, hi, keys);
                for (const engine::BrickKey& b : keys) in.bricks.push_back(std::make_pair(b, std::make_shared<engine::Brick>(*w.edits().find(b))));
            }
            GroundTile out;
            build_ground(G.world(), G.params(), G.table(), in, out);
            for (float v : out.heights) add(q, v);
            for (float v : out.verts) add(q, v);
            if (dug) break;
        }
    };
    tiles(of[2], false);
    const float mx = (float(tx) + 0.5f) * kGroundTile, mz = (float(tz) + 0.5f) * kGroundTile;
    w.dig(mx, G.height(mx, mz) - 1.0f, mz, 3.0f, -4.0f, 1);
    w.dig(mx + 2.0f, G.height(mx, mz) - 4.0f, mz, 2.0f, -4.0f, 1);
    tiles(of[3], true);
    const struct { const char* what; long long n; double sum, square; uint32_t bits; } pinned[4] = {
        {"heights", 6561, -569270.882, 144196168.0, 0x7dd1400cu}, {"the field", 4000, 2850.16548, 59809.4072, 0x547b4f10u}, {"tiles", 13872, 316145.548, 18231077.3, 0x713ecb77u}, {"a tile dug", 5427, 2386587.86, 2.86063696e+09, 0x171ab621u}};
    for (int i = 0; i < 4; ++i) {
        const double off = std::fabs(of[i].sum - pinned[i].sum) / double((std::max)(1ll, of[i].n)), off2 = std::fabs(of[i].square - pinned[i].square) / (1.0 + std::fabs(pinned[i].square));
        std::snprintf(line, sizeof line, "%s are as on Windows%s: %lld, %.9g, %.9g, %08xu", pinned[i].what, of[i].bits == pinned[i].bits ? ", to the bit" : "", of[i].n, of[i].sum, of[i].square, of[i].bits);
        check(of[i].n == pinned[i].n && off < 5.0e-5 && off2 < 1.0e-6, line);
    }
}

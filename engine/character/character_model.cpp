#include "engine/character/character_model.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace engine {

namespace {

const float kPi = 3.14159265f;

// Quaternions are (x, y, z, w), Hamilton products, rotating column vectors.
void qmul(const float a[4], const float b[4], float o[4]) {
    const float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                        a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
                        a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    std::memcpy(o, r, sizeof r);
}

void qconj(const float a[4], float o[4]) { o[0] = -a[0]; o[1] = -a[1]; o[2] = -a[2]; o[3] = a[3]; }

void qnorm(float q[4]) {
    const float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (l > 0.0f) for (int k = 0; k < 4; ++k) q[k] /= l;
}

void qaxis(const float axis[3], float angle, float o[4]) {
    const float s = std::sin(0.5f * angle);
    o[0] = axis[0] * s; o[1] = axis[1] * s; o[2] = axis[2] * s; o[3] = std::cos(0.5f * angle);
}

void qrot(const float q[4], const float v[3], float o[3]) {
    // v + 2w (q x v) + 2 q x (q x v)
    const float t[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]),
                        2.0f * (q[0] * v[1] - q[1] * v[0])};
    const float r[3] = {v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]),
                        v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]),
                        v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0])};
    o[0] = r[0]; o[1] = r[1]; o[2] = r[2];
}

// Normalised lerp, the short way round.
void qnlerp(const float a[4], const float b[4], float t, float o[4]) {
    const float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    const float sb = d < 0.0f ? -1.0f : 1.0f;
    for (int k = 0; k < 4; ++k) o[k] = a[k] * (1.0f - t) + b[k] * t * sb;
    qnorm(o);
}

// The shortest rotation taking unit a to unit b.
void qarc(const float a[3], const float b[3], float o[4]) {
    const float c[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    const float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    o[0] = c[0]; o[1] = c[1]; o[2] = c[2]; o[3] = 1.0f + d;
    if (o[3] < 1e-6f) { o[0] = 0.0f; o[1] = 0.0f; o[2] = 1.0f; o[3] = 0.0f; }
    qnorm(o);
}

// Rotation part of a 3 x 4 row matrix to a quaternion (orthonormal assumed).
void mat_to_q(const float m[12], float q[4]) {
    const float m00 = m[0], m01 = m[1], m02 = m[2], m10 = m[4], m11 = m[5], m12 = m[6], m20 = m[8], m21 = m[9],
                m22 = m[10];
    const float tr = m00 + m11 + m22;
    if (tr > 0.0f) {
        const float s = std::sqrt(tr + 1.0f) * 2.0f;
        q[3] = 0.25f * s; q[0] = (m21 - m12) / s; q[1] = (m02 - m20) / s; q[2] = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q[3] = (m21 - m12) / s; q[0] = 0.25f * s; q[1] = (m01 + m10) / s; q[2] = (m02 + m20) / s;
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q[3] = (m02 - m20) / s; q[0] = (m01 + m10) / s; q[1] = 0.25f * s; q[2] = (m12 + m21) / s;
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q[3] = (m10 - m01) / s; q[0] = (m02 + m20) / s; q[1] = (m12 + m21) / s; q[2] = 0.25f * s;
    }
    qnorm(q);
}

void q_to_mat(const float q[4], float m[9]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    m[0] = 1 - 2 * (y * y + z * z); m[1] = 2 * (x * y - z * w);     m[2] = 2 * (x * z + y * w);
    m[3] = 2 * (x * y + z * w);     m[4] = 1 - 2 * (x * x + z * z); m[5] = 2 * (y * z - x * w);
    m[6] = 2 * (x * z - y * w);     m[7] = 2 * (y * z + x * w);     m[8] = 1 - 2 * (x * x + y * y);
}

float smooth(float a, float b, float x) {
    float t = (x - a) / (b - a);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

float lerpf(float a, float b, float t) { return a + (b - a) * t; }

// The head joint's height over the capsule's feet while swimming: the eye
// (1.6 m) sits about at the water, the head joint at the base of the skull.
const float kSwimHeadY = 1.30f;

// Gait curves, degrees at 0%, 10% ... 90% of the cycle from heel strike,
// periodic. Walking after Winter (1991), running after Novacheck (1998),
// rounded; hip and knee are flexion, the ankle plantarflexion (toes down).
const float kWalkHip[10]   = {25, 22, 12, 3, -5, -10, -5, 10, 22, 27};
const float kWalkKnee[10]  = {5, 15, 12, 6, 5, 15, 38, 58, 45, 15};
const float kWalkAnkle[10] = {0, 6, -3, -8, -10, 5, 18, 8, 0, -2};
const float kRunHip[10]    = {30, 22, 10, -2, -12, -8, 10, 30, 45, 40};
const float kRunKnee[10]   = {20, 38, 30, 18, 15, 45, 85, 105, 80, 35};
const float kRunAnkle[10]  = {-5, -15, -18, -5, 20, 15, 5, 0, -5, -8};

// Periodic Catmull-Rom through the ten knots.
float gait_curve(const float k[10], float g) {
    g -= std::floor(g);
    const float x = g * 10.0f;
    const int i = int(x);
    const float t = x - float(i);
    const float p0 = k[(i + 9) % 10], p1 = k[i % 10], p2 = k[(i + 1) % 10], p3 = k[(i + 2) % 10];
    return 0.5f * (2.0f * p1 + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t +
                   (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t * t * t);
}

float approach(float cur, float target, float rate, float dt) {
    return cur + (target - cur) * (1.0f - std::exp(-rate * dt));
}

template <class T> bool rd(const uint8_t*& p, const uint8_t* end, T& out) {
    if (size_t(end - p) < sizeof(T)) return false;
    std::memcpy(&out, p, sizeof(T));
    p += sizeof(T);
    return true;
}

}  // namespace

bool CharacterModel::load(const std::string& path, std::string& error) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { error = "no character pack at " + path + " -- run python -I tools/models/pack_character.py"; return false; }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> data(size_t(size > 0 ? size : 0));
    const size_t got = data.empty() ? 0 : std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    if (got != data.size() || data.size() < 36 || std::memcmp(data.data(), "CHR1", 4) != 0) {
        error = path + ": not a CHR1 character pack";
        return false;
    }
    const uint8_t* p = data.data() + 4;
    const uint8_t* end = data.data() + data.size();
    uint32_t hdr[7];
    for (int k = 0; k < 7; ++k) rd(p, end, hdr[k]);
    if (hdr[0] != 1u || hdr[1] == 0u || hdr[1] > 255u || hdr[5] == 0u || hdr[6] == 0u || hdr[6] > 16u) {
        error = path + ": unsupported character pack";
        return false;
    }
    const uint32_t nj = hdr[1], nv = hdr[2], ni = hdr[3], nm = hdr[4];
    tex_size = hdr[5];
    tex_mips = hdr[6];
    float rm[16];
    for (float& v : rm) if (!rd(p, end, v)) { error = path + ": truncated"; return false; }
    std::memcpy(root, rm, sizeof root);
    joints.resize(nj);
    for (uint32_t j = 0; j < nj; ++j) {
        CharacterJoint& J = joints[j];
        char name[33] = {};
        if (size_t(end - p) < 32) { error = path + ": truncated joints"; return false; }
        std::memcpy(name, p, 32);
        p += 32;
        J.name = name;
        int32_t par = -1;
        rd(p, end, par);
        J.parent = par;
        for (float& v : J.t) rd(p, end, v);
        for (float& v : J.q) rd(p, end, v);
        for (float& v : J.s) rd(p, end, v);
        float ib[16];
        for (float& v : ib) if (!rd(p, end, v)) { error = path + ": truncated joints"; return false; }
        std::memcpy(J.inv_bind, ib, sizeof J.inv_bind);
        if (J.parent >= int(j)) { error = path + ": a joint's parent comes after it"; return false; }
    }
    const size_t vbytes = size_t(nv) * sizeof(CharacterVertex), ibytes = size_t(ni) * 4;
    if (size_t(end - p) < vbytes + ibytes) { error = path + ": truncated mesh"; return false; }
    vertices.resize(nv);
    std::memcpy(vertices.data(), p, vbytes);
    p += vbytes;
    indices.resize(ni);
    std::memcpy(indices.data(), p, ibytes);
    p += ibytes;
    materials.resize(nm);
    for (uint32_t m = 0; m < nm; ++m) {
        char name[33] = {};
        if (size_t(end - p) < 40) { error = path + ": truncated materials"; return false; }
        std::memcpy(name, p, 32);
        p += 32;
        materials[m].name = name;
        uint32_t flags = 0;
        rd(p, end, materials[m].roughness);
        rd(p, end, flags);
        materials[m].double_sided = (flags & 1u) != 0;
    }
    size_t per = 0;
    for (uint32_t k = 0; k < tex_mips; ++k) {
        const size_t s = (std::max)(tex_size >> k, 1u);
        per += s * s * 4;
    }
    if (size_t(end - p) < per * nm * 2) { error = path + ": truncated textures"; return false; }
    tex_a.assign(nm, std::vector<uint8_t>());
    tex_b.assign(nm, std::vector<uint8_t>());
    for (uint32_t m = 0; m < nm; ++m) { tex_a[m].assign(p, p + per); p += per; }
    for (uint32_t m = 0; m < nm; ++m) { tex_b[m].assign(p, p + per); p += per; }
    for (const CharacterVertex& v : vertices)
        for (int k = 0; k < 4; ++k)
            if (v.joints[k] >= nj || v.material >= nm) { error = path + ": a vertex names a joint or material that is not there"; return false; }
    for (uint32_t i : indices)
        if (i >= nv) { error = path + ": an index past the vertices"; return false; }

    // The rest pose in model space, scale ignored (the kit's is 1).
    float root_q[4];
    mat_to_q(root, root_q);
    for (size_t j = 0; j < joints.size(); ++j) {
        CharacterJoint& J = joints[j];
        if (J.parent < 0) {
            qmul(root_q, J.q, J.rest_q);
            for (int k = 0; k < 3; ++k)
                J.rest_p[k] = root[k * 4 + 0] * J.t[0] + root[k * 4 + 1] * J.t[1] + root[k * 4 + 2] * J.t[2] + root[k * 4 + 3];
        } else {
            const CharacterJoint& P = joints[size_t(J.parent)];
            qmul(P.rest_q, J.q, J.rest_q);
            float t[3];
            qrot(P.rest_q, J.t, t);
            for (int k = 0; k < 3; ++k) J.rest_p[k] = P.rest_p[k] + t[k];
        }
        qnorm(J.rest_q);
    }
    height = 0.0f;
    for (const CharacterVertex& v : vertices) height = (std::max)(height, v.pos[1]);
    return true;
}

int CharacterModel::find(const char* name) const {
    for (size_t j = 0; j < joints.size(); ++j)
        if (joints[j].name == name) return int(j);
    return -1;
}

// --- the animation library ----------------------------------------------------

bool AnimLibrary::load(const std::string& path, const CharacterModel& target, std::string& error) {
    clips.clear();
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { error = "no animation pack at " + path + " -- run python -I tools/models/pack_character.py"; return false; }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> data(size_t(size > 0 ? size : 0));
    const size_t got = data.empty() ? 0 : std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    if (got != data.size() || data.size() < 20 || std::memcmp(data.data(), "ANM1", 4) != 0) {
        error = path + ": not an ANM1 animation pack";
        return false;
    }
    const uint8_t* p = data.data() + 4;
    const uint8_t* end = data.data() + data.size();
    uint32_t version = 0, nl = 0, nc = 0;
    float fps = 0.0f;
    rd(p, end, version); rd(p, end, nl); rd(p, end, nc); rd(p, end, fps);
    if (version != 1u || nl == 0u || nl > 255u || nc > 1024u) { error = path + ": unsupported animation pack"; return false; }
    std::vector<std::string> lname(nl);
    std::vector<int> lpar(nl);
    std::vector<float> lt(nl * 3), lq(nl * 4);
    for (uint32_t j = 0; j < nl; ++j) {
        if (size_t(end - p) < 32 + 4 + 28) { error = path + ": truncated joints"; return false; }
        char name[33] = {};
        std::memcpy(name, p, 32);
        p += 32;
        lname[j] = name;
        int32_t par = -1;
        rd(p, end, par);
        if (par >= int(j)) { error = path + ": a joint's parent comes after it"; return false; }
        lpar[j] = par;
        for (int k = 0; k < 3; ++k) rd(p, end, lt[j * 3 + k]);
        for (int k = 0; k < 4; ++k) rd(p, end, lq[j * 4 + k]);
    }
    struct Head { std::string name; uint32_t frames; float dur, speed, phase0; uint32_t flags; };
    std::vector<Head> heads(nc);
    for (uint32_t c = 0; c < nc; ++c) {
        if (size_t(end - p) < 32 + 20) { error = path + ": truncated clips"; return false; }
        char name[33] = {};
        std::memcpy(name, p, 32);
        p += 32;
        heads[c].name = name;
        rd(p, end, heads[c].frames); rd(p, end, heads[c].dur); rd(p, end, heads[c].speed);
        rd(p, end, heads[c].phase0); rd(p, end, heads[c].flags);
        if (heads[c].frames == 0u || heads[c].frames > 100000u || !(heads[c].dur > 0.0f)) {
            error = path + ": a clip with no frames";
            return false;
        }
    }

    // The library's rest pose in model space (its skeleton's parent is the
    // identity; the packer checks), and the character's, joint by joint.
    std::vector<float> lg_q(nl * 4), lg_p(nl * 3);
    for (uint32_t j = 0; j < nl; ++j) {
        if (lpar[j] < 0) {
            std::memcpy(&lg_q[j * 4], &lq[j * 4], 16);
            std::memcpy(&lg_p[j * 3], &lt[j * 3], 12);
        } else {
            const size_t pj = size_t(lpar[j]);
            qmul(&lg_q[pj * 4], &lq[j * 4], &lg_q[j * 4]);
            float t[3];
            qrot(&lg_q[pj * 4], &lt[j * 3], t);
            for (int k = 0; k < 3; ++k) lg_p[j * 3 + k] = lg_p[pj * 3 + k] + t[k];
        }
        qnorm(&lg_q[j * 4]);
    }
    const size_t nj = target.joints.size();
    std::vector<int> map(nj, -1);
    int mapped = 0;
    for (size_t c = 0; c < nj; ++c)
        for (uint32_t l = 0; l < nl; ++l)
            if (lname[l] == target.joints[c].name) { map[c] = int(l); ++mapped; break; }
    // Global retarget: C = G * Lrest^-1 * Crest, so D = Lrest^-1 * Crest per joint.
    std::vector<float> D(nj * 4);
    for (size_t c = 0; c < nj; ++c) {
        if (map[c] < 0) continue;
        float inv[4];
        qconj(&lg_q[size_t(map[c]) * 4], inv);
        qmul(inv, target.joints[c].rest_q, &D[c * 4]);
    }
    float root_q[4], root_inv[4];
    mat_to_q(target.root, root_q);
    qconj(root_q, root_inv);
    const int cp = target.find("pelvis");
    int lp = -1;
    for (uint32_t l = 0; l < nl; ++l) if (lname[l] == "pelvis") lp = int(l);
    const float ratio = (cp >= 0 && lp >= 0 && lg_p[size_t(lp) * 3 + 1] > 0.1f)
                            ? target.joints[size_t(cp)].rest_p[1] / lg_p[size_t(lp) * 3 + 1] : 1.0f;

    clips.resize(nc);
    std::vector<float> G(nl * 4), C(nj * 4), rec(nl * 7);
    const size_t frame_bytes = size_t(nl) * 7 * 4;
    for (uint32_t c = 0; c < nc; ++c) {
        const Head& h = heads[c];
        AnimClip& A = clips[c];
        A.name = h.name;
        A.frames = h.frames;
        A.duration = h.dur;
        A.speed = h.speed;
        A.phase0 = h.phase0;
        A.loop = (h.flags & 1u) != 0;
        A.q.assign(size_t(h.frames) * nj * 4, 0.0f);
        A.pelvis.assign(size_t(h.frames) * 3, 0.0f);
        if (size_t(end - p) < frame_bytes * h.frames) { error = path + ": truncated clip data"; clips.clear(); return false; }
        for (uint32_t fr = 0; fr < h.frames; ++fr) {
            std::memcpy(rec.data(), p, frame_bytes);   // q[4] t[3] per library joint
            p += frame_bytes;
            for (uint32_t l = 0; l < nl; ++l) {
                if (lpar[l] < 0) std::memcpy(&G[l * 4], &rec[l * 7], 16);
                else qmul(&G[size_t(lpar[l]) * 4], &rec[l * 7], &G[l * 4]);
                qnorm(&G[l * 4]);
            }
            float* out = &A.q[size_t(fr) * nj * 4];
            for (size_t j = 0; j < nj; ++j) {
                const CharacterJoint& J = target.joints[j];
                if (map[j] >= 0) qmul(&G[size_t(map[j]) * 4], &D[j * 4], &C[j * 4]);
                else if (J.parent >= 0) qmul(&C[size_t(J.parent) * 4], J.q, &C[j * 4]);
                else qmul(root_q, J.q, &C[j * 4]);
                qnorm(&C[j * 4]);
                float pinv[4];
                if (J.parent >= 0) qconj(&C[size_t(J.parent) * 4], pinv);
                else std::memcpy(pinv, root_inv, 16);
                qmul(pinv, &C[j * 4], &out[j * 4]);
                qnorm(&out[j * 4]);
            }
            if (cp >= 0) {
                const float* rt = lp >= 0 ? &rec[size_t(lp) * 7 + 4] : nullptr;
                for (int k = 0; k < 3; ++k)
                    A.pelvis[size_t(fr) * 3 + k] = target.joints[size_t(cp)].t[k] +
                        (rt ? (rt[k] - lt[size_t(lp) * 3 + k]) * ratio : 0.0f);
            }
        }
    }
    char buf[200];
    std::snprintf(buf, sizeof buf, "%s: %u clips, %d of %zu joints mapped, hip height ratio %.3f", path.c_str(), nc,
                  mapped, nj, ratio);
    note = buf;
    return true;
}

int AnimLibrary::find(const char* name) const {
    for (size_t c = 0; c < clips.size(); ++c)
        if (clips[c].name == name) return int(c);
    return -1;
}

// --- the animator -------------------------------------------------------------

void CharacterAnimator::bind(const CharacterModel* m, const AnimLibrary* lib) {
    model_ = m;
    lib_ = (m && lib && !lib->clips.empty()) ? lib : nullptr;
    if (!m) return;
    const size_t n = m->joints.size();
    local_q_.assign(n * 4, 0.0f);
    global_m_.assign(n * 12, 0.0f);
    pelvis_ = m->find("pelvis");
    spine_[0] = m->find("spine_01"); spine_[1] = m->find("spine_02"); spine_[2] = m->find("spine_03");
    neck_ = m->find("neck_01");
    head_ = m->find("Head");
    const char* side[2] = {"_l", "_r"};
    for (int s = 0; s < 2; ++s) {
        auto j = [&](const char* base) { return m->find((std::string(base) + side[s]).c_str()); };
        thigh_[s] = j("thigh"); calf_[s] = j("calf"); foot_[s] = j("foot"); ball_[s] = j("ball");
        clav_[s] = j("clavicle"); upper_[s] = j("upperarm"); lower_[s] = j("lowerarm"); hand_[s] = j("hand");
        fingers_[s].clear();
        thumbs_[s].clear();
        for (const char* f : {"index", "middle", "ring", "pinky"})
            for (const char* k : {"_01", "_02", "_03"}) {
                const int i = j((std::string(f) + k).c_str());
                if (i >= 0) fingers_[s].push_back(i);
            }
        for (const char* k : {"_02", "_03"}) {
            const int i = j((std::string("thumb") + k).c_str());
            if (i >= 0) thumbs_[s].push_back(i);
        }
        // From the T-pose's arm direction to hanging 10 degrees out from the
        // side, and to 40 degrees below level for the air.
        if (upper_[s] >= 0 && lower_[s] >= 0) {
            const float* a = m->joints[size_t(upper_[s])].rest_p;
            const float* b = m->joints[size_t(lower_[s])].rest_p;
            float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            for (float& v : d) v /= (l > 0.0f ? l : 1.0f);
            const float out = d[0] >= 0.0f ? 1.0f : -1.0f;
            const float hang[3] = {out * std::sin(0.17f), -std::cos(0.17f), 0.0f};
            const float half[3] = {out * std::cos(0.70f), -std::sin(0.70f), 0.0f};
            qarc(d, hang, arm_down_[s]);
            qarc(d, half, arm_half_[s]);
        }
    }
    phase_ = 0.0f;
    if (lib_) {
        c_idle_ = lib_->find("Idle_Loop");
        c_walk_ = lib_->find("Walk_Loop");
        c_jog_ = lib_->find("Jog_Fwd_Loop");
        c_sprint_ = lib_->find("Sprint_Loop");
        c_air_ = lib_->find("Jump_Loop");
        c_land_ = lib_->find("Jump_Land");
        c_swim_idle_ = lib_->find("Swim_Idle_Loop");
        c_swim_fwd_ = lib_->find("Swim_Fwd_Loop");
        c_torch_ = lib_->find("Idle_Torch_Loop");

        c_action_ = lib_->find("Sword_Attack");
        c_crouch_idle_ = lib_->find("Crouch_Idle_Loop");
        c_crouch_fwd_ = lib_->find("Crouch_Fwd_Loop");
        // Masks: the upper body (spine_01 and everything it carries) and the
        // right arm (clavicle_r down), by walking each joint's parents.
        const int spine = m->find("spine_01"), clav_r = m->find("clavicle_r");
        upper_mask_.assign(n, 0);
        right_arm_mask_.assign(n, 0);
        for (size_t j = 0; j < n; ++j)
            for (int a = int(j); a >= 0; a = m->joints[size_t(a)].parent) {
                if (a == spine) upper_mask_[j] = 1;
                if (a == clav_r) right_arm_mask_[j] = 1;
            }
        pose_a_.resize(n);
        pose_b_.resize(n);
        pose_c_.resize(n);
    }
    compute_grip();
}

// ADR-025 decision 1: the grip socket from this model's own fist. The library
// holds a closed fist through nearly every clip (Idle_Loop's fingers are
// curled 77 degrees), so its first frame is the fist; the curled fingers'
// joints, knuckle to tip, run three quarters of the way round the hole and
// their mean is its middle. The socket is stored in hand_r's frame, so it
// rides the hand through every clip and the swing.
void CharacterAnimator::compute_grip() {
    grip_ok_ = false;
    grip_report_ = GripReport();
    right_fingers_mask_.clear();
    if (!model_ || !lib_ || c_idle_ < 0 || hand_[1] < 0) return;
    const CharacterModel& M = *model_;
    const size_t n = M.joints.size();
    const int hand = hand_[1];
    const int idx1 = M.find("index_01_r"), pnk1 = M.find("pinky_01_r"), mid1 = M.find("middle_01_r");
    if (idx1 < 0 || pnk1 < 0 || mid1 < 0) return;
    // The right hand's fingers: everything hand_r carries, not hand_r itself.
    right_fingers_mask_.assign(n, 0);
    for (size_t j = 0; j < n; ++j)
        for (int a = M.joints[j].parent; a >= 0; a = M.joints[size_t(a)].parent)
            if (a == hand) { right_fingers_mask_[j] = 1; break; }
    // ... and the left's, for a bow.
    left_fingers_mask_.assign(n, 0);
    for (size_t j = 0; j < n; ++j)
        for (int a = M.joints[j].parent; a >= 0; a = M.joints[size_t(a)].parent)
            if (a == hand_[0]) { left_fingers_mask_[j] = 1; break; }
    {
        int k = 0;
        for (const char* f : {"index", "middle", "ring", "pinky"})
            for (const char* e : {"_01_l", "_02_l"}) left_loop_[k++] = M.find((std::string(f) + e).c_str());
    }
    fist_.resize(n);
    sample(c_idle_, 0.0f, fist_);
    // Pose the whole body in it, to read the joints in model space.
    std::memcpy(local_q_.data(), fist_.q.data(), fist_.q.size() * sizeof(float));
    std::memcpy(pelvis_t_, fist_.pelvis, sizeof pelvis_t_);
    pelvis_t_on_ = true;
    pelvis_offset_[0] = pelvis_offset_[1] = pelvis_offset_[2] = 0.0f;
    finish_globals();
    auto pos = [&](int j, float o[3]) {
        const float* g = &global_m_[size_t(j) * 12];
        o[0] = g[3]; o[1] = g[7]; o[2] = g[11];
    };
    float c[3] = {0, 0, 0};
    std::vector<int> loop;
    for (const char* f : {"index", "middle", "ring", "pinky"})
        for (const char* k : {"_01_r", "_02_r", "_03_r", "_04_leaf_r"}) {
            const int j = M.find((std::string(f) + k).c_str());
            if (j < 0) continue;
            loop.push_back(j);
            float p[3];
            pos(j, p);
            for (int a = 0; a < 3; ++a) c[a] += p[a];
        }
    if (loop.size() < 8) { pelvis_t_on_ = false; return; }
    for (float& v : c) v /= float(loop.size());
    float pi[3], pp[3], pm[3], ph[3];
    pos(idx1, pi); pos(pnk1, pp); pos(mid1, pm); pos(hand, ph);
    float y[3] = {pi[0] - pp[0], pi[1] - pp[1], pi[2] - pp[2]};
    float yl = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
    if (yl < 1e-5f) { pelvis_t_on_ = false; return; }
    for (float& v : y) v /= yl;
    float z[3] = {pm[0] - ph[0], pm[1] - ph[1], pm[2] - ph[2]};
    float zl = std::sqrt(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
    if (zl < 1e-5f) { pelvis_t_on_ = false; return; }
    for (float& v : z) v /= zl;
    const float d = y[0] * z[0] + y[1] * z[1] + y[2] * z[2];
    grip_report_.axis_dot_edge = d;
    for (int a = 0; a < 3; ++a) z[a] -= d * y[a];
    zl = std::sqrt(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
    if (zl < 1e-5f) { pelvis_t_on_ = false; return; }
    for (float& v : z) v /= zl;
    const float x[3] = {y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2], y[0] * z[1] - y[1] * z[0]};
    // How wide the hole is: the loop's joints from the axis through c.
    float r = 0.0f;
    for (int j : loop) {
        float p[3];
        pos(j, p);
        float v[3] = {p[0] - c[0], p[1] - c[1], p[2] - c[2]};
        const float along = v[0] * y[0] + v[1] * y[1] + v[2] * y[2];
        for (int a = 0; a < 3; ++a) v[a] -= along * y[a];
        r += std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    }
    grip_report_.hole_r = r / float(loop.size());
    grip_report_.palm = std::sqrt((c[0] - ph[0]) * (c[0] - ph[0]) + (c[1] - ph[1]) * (c[1] - ph[1]) +
                                  (c[2] - ph[2]) * (c[2] - ph[2]));
    // Into hand_r's frame: grip = G_hand^-1 * S, G_hand's rotation orthonormal.
    const float* G = &global_m_[size_t(hand) * 12];
    const float S[3][4] = {{x[0], y[0], z[0], c[0]}, {x[1], y[1], z[1], c[1]}, {x[2], y[2], z[2], c[2]}};
    const float t[3] = {G[3], G[7], G[11]};
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            // (R^T)[row][k] = G[k][row]
            float s = 0.0f;
            for (int k = 0; k < 3; ++k) s += G[k * 4 + row] * (col < 3 ? S[k][col] : S[k][3] - t[k]);
            grip_[row * 4 + col] = s;
        }
    pelvis_t_on_ = false;
    grip_ok_ = true;
    grip_report_.ok = true;
}

bool CharacterAnimator::held_matrix(const float feet[3], float yaw, float out[12]) const {
    if (!model_ || !grip_ok_ || hand_[1] < 0) return false;
    const float* G = &global_m_[size_t(hand_[1]) * 12];
    float S[12];   // model space: G_hand * grip
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            S[r * 4 + k] = G[r * 4 + 0] * grip_[0 * 4 + k] + G[r * 4 + 1] * grip_[1 * 4 + k] +
                           G[r * 4 + 2] * grip_[2 * 4 + k] + (k == 3 ? G[r * 4 + 3] : 0.0f);
    float I[9], H[12];   // ... and the thing's own place in the fist (a move's)
    q_to_mat(item_q_, I);
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k)
            H[r * 4 + k] = S[r * 4 + 0] * I[k] + S[r * 4 + 1] * I[3 + k] + S[r * 4 + 2] * I[6 + k];
        H[r * 4 + 3] = S[r * 4 + 0] * item_t_[0] + S[r * 4 + 1] * item_t_[1] + S[r * 4 + 2] * item_t_[2] + S[r * 4 + 3];
    }
    // The world placement skin() uses.
    const float k = scale_;
    const float c = std::cos(yaw) * k, s = std::sin(yaw) * k;
    const float W[12] = {c, 0, s, feet[0], 0, k, 0, feet[1] - k * drop_, -s, 0, c, feet[2]};
    for (int r = 0; r < 3; ++r)
        for (int kk = 0; kk < 4; ++kk)
            out[r * 4 + kk] = W[r * 4 + 0] * H[0 * 4 + kk] + W[r * 4 + 1] * H[1 * 4 + kk] +
                              W[r * 4 + 2] * H[2 * 4 + kk] + (kk == 3 ? W[r * 4 + 3] : 0.0f);
    return true;
}

float CharacterAnimator::fist_error_deg() const {
    if (!grip_ok_ || right_fingers_mask_.empty()) return 0.0f;
    float worst = 0.0f;
    for (size_t j = 0; j < right_fingers_mask_.size(); ++j) {
        if (!right_fingers_mask_[j]) continue;
        const float* a = &local_q_[j * 4];
        const float* b = &fist_.q[j * 4];
        float d = std::fabs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
        d = d > 1.0f ? 1.0f : d;
        const float deg = 2.0f * std::acos(d) * 57.29578f;
        if (deg > worst) worst = deg;
    }
    return worst;
}

// Fold a MODEL-SPACE rotation at the rest pose into joint j's local rotation:
// local' = local * (rest^-1 * q * rest). With the parents at rest, joint j's
// global becomes q * rest -- the rotation about the model-space axis at the
// joint -- and posed parents carry it along.
// A swing of the tool in hand. The clip is the tool's own (items.json
// `tool.anim`); a library that lacks it falls back to the axe's, and with
// no library at all the procedural gait simply keeps walking -- the BLOW
// still lands on time, which is the Swing's business, not the animator's.
void CharacterAnimator::trigger_action(const char* clip, float len) {
    action_clip_ = (lib_ && clip && clip[0]) ? lib_->find(clip) : -1;
    action_len_ = len;
    action_t_ = 0.0f;
}

void CharacterAnimator::apply(int j, const float q_model[4]) {
    if (j < 0) return;
    const float* rq = model_->joints[size_t(j)].rest_q;
    float inv[4], t[4], d[4];
    qconj(rq, inv);
    qmul(inv, q_model, t);
    qmul(t, rq, d);
    float* l = &local_q_[size_t(j) * 4];
    float o[4];
    qmul(l, d, o);
    qnorm(o);
    std::memcpy(l, o, sizeof o);
}

void CharacterAnimator::update(const LocomotionInput& in) {
    if (!model_) return;
    const CharacterModel& M = *model_;
    const float dt = in.dt;
    const bool ground = in.grounded && !in.swimming;
    move_ = approach(move_, ground ? smooth(0.15f, 1.2f, in.speed) : 0.0f, 8.0f, dt);
    run_ = approach(run_, smooth(2.2f, 5.0f, in.speed), 5.0f, dt);
    air_ = approach(air_, (!in.grounded && !in.swimming) ? 1.0f : 0.0f, in.grounded ? 12.0f : 6.0f, dt);
    swim_ = approach(swim_, in.swimming ? 1.0f : 0.0f, 4.0f, dt);
    crouch_ = approach(crouch_, (in.crouch && !in.swimming) ? 1.0f : 0.0f, 8.0f, dt);
    for (size_t j = 0; j < M.joints.size(); ++j) std::memcpy(&local_q_[j * 4], M.joints[j].q, 16);
    pelvis_offset_[0] = pelvis_offset_[1] = pelvis_offset_[2] = 0.0f;
    pelvis_t_on_ = false;
    if (lib_) pose_clips(in);
    else pose_procedural(in);
    finish_globals();
    apply_move(in);

    // The lowest of the four contact points -- each heel and ball -- goes back
    // to the ground, so the stance foot is planted at any stride without IK.
    // On the ground only; in the air and the water the pose hangs from the
    // capsule as it is.
    float drop = 1e9f;
    for (int s = 0; s < 2; ++s) {
        if (foot_[s] < 0 || ball_[s] < 0) continue;
        const CharacterJoint& F = M.joints[size_t(foot_[s])];
        const float* g = &global_m_[size_t(foot_[s]) * 12];
        // The heel: under and behind the ankle at rest.
        const float heel_rest[3] = {F.rest_p[0], 0.0f, F.rest_p[2] - 0.05f};
        const float rel[3] = {heel_rest[0] - F.rest_p[0], heel_rest[1] - F.rest_p[1], heel_rest[2] - F.rest_p[2]};
        // Posed global rotation times rest^-1 carries a model-space offset.
        float gq[4], inv[4], d[4], v[3];
        mat_to_q(g, gq);
        qconj(F.rest_q, inv);
        qmul(gq, inv, d);
        qrot(d, rel, v);
        const float heel_y = g[7] + v[1];
        drop = (std::min)(drop, heel_y - heel_rest[1]);
        const float* gb = &global_m_[size_t(ball_[s]) * 12];
        drop = (std::min)(drop, gb[7] - M.joints[size_t(ball_[s])].rest_p[1]);
    }
    if (drop > 1e8f) drop = 0.0f;
    // The clips are authored with their feet on the ground; the drop only
    // mends retargeting's few centimetres. Uncapped it pulled a run's flight
    // phase down 18 cm and glued a foot to the ground.
    if (lib_ && drop > 0.02f) drop = 0.02f;
    drop_ = (drop * (1.0f - air_) - sole_) * (1.0f - swim_);
    // In the water the head rides at the surface, where buoyancy holds the
    // eye: the swim clips lay the body level at the pelvis's height, which
    // stood on the capsule's feet would be a metre and more under water.
    // kSwimHeadY is in the WORLD's metres and the drop in the model's.
    if (swim_ > 0.0f && head_ >= 0)
        drop_ -= swim_ * (kSwimHeadY / scale_ - global_m_[size_t(head_) * 12 + 7]);
    solve_digitigrade();
}

// --- clips --------------------------------------------------------------------

void CharacterAnimator::sample(int clip, float time, AnimPose& out) const {
    const AnimClip& c = lib_->clips[size_t(clip)];
    const size_t nj = model_->joints.size();
    int i0, i1;
    float f;
    if (c.loop) {
        float u = time / c.duration;
        u -= std::floor(u);
        const float x = u * float(c.frames);
        i0 = int(x) % int(c.frames);
        i1 = (i0 + 1) % int(c.frames);
        f = x - std::floor(x);
    } else {
        float u = time / c.duration;
        u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
        const float x = u * float(c.frames - 1);
        i0 = (std::min)(int(x), int(c.frames) - 2);
        if (i0 < 0) i0 = 0;
        i1 = (std::min)(i0 + 1, int(c.frames) - 1);
        f = x - float(i0);
    }
    const float* a = &c.q[size_t(i0) * nj * 4];
    const float* b = &c.q[size_t(i1) * nj * 4];
    for (size_t j = 0; j < nj; ++j) qnlerp(a + j * 4, b + j * 4, f, &out.q[j * 4]);
    for (int k = 0; k < 3; ++k)
        out.pelvis[k] = lerpf(c.pelvis[size_t(i0) * 3 + k], c.pelvis[size_t(i1) * 3 + k], f);
}

void CharacterAnimator::sample_phase(int clip, float phase, AnimPose& out) const {
    const AnimClip& c = lib_->clips[size_t(clip)];
    float u = phase + c.phase0;
    u -= std::floor(u);
    sample(clip, u * c.duration, out);
}

namespace {

// a = a blended towards b by w, over the joints the mask allows (all if
// none); the pelvis's translation only when it is asked for.
void pose_blend(AnimPose& a, const AnimPose& b, float w, const std::vector<uint8_t>* mask, bool pelvis) {
    if (w <= 0.0f) return;
    if (w > 1.0f) w = 1.0f;
    const size_t nj = a.q.size() / 4;
    for (size_t j = 0; j < nj; ++j) {
        if (mask && !(*mask)[j]) continue;
        qnlerp(&a.q[j * 4], &b.q[j * 4], w, &a.q[j * 4]);
    }
    if (pelvis) for (int k = 0; k < 3; ++k) a.pelvis[k] = lerpf(a.pelvis[k], b.pelvis[k], w);
}

}  // namespace

// Locomotion: idle, walk, jog and sprint on one phase, the pair either side
// of the speed blended, advanced by distance over the blended stride; the air
// and the landing; swimming; then the masked layers -- the torch arm, the
// swing of the axe.
void CharacterAnimator::pose_clips(const LocomotionInput& in) {
    const AnimLibrary& L = *lib_;
    const float dt = in.dt, v = in.speed;
    const bool airborne = !in.grounded && !in.swimming;
    const float ct = dt * tempo_;   // the clips' own time
    idle_t_ += ct;
    // A clip's speed is the model's at its own size; drawn smaller, the same
    // stride covers less ground (set_scale).
    auto spd = [&](int c, float d) {
        return scale_ * ((c >= 0 && L.clips[size_t(c)].speed > 0.05f) ? L.clips[size_t(c)].speed : d);
    };
    auto stride = [&](int c, float d) { return c >= 0 ? spd(c, d) * L.clips[size_t(c)].duration : d; };
    const float sw = spd(c_walk_, 1.0f), sj = spd(c_jog_, 5.0f), ss = spd(c_sprint_, 8.0f);
    int ca, cb;
    float t;
    if (v <= sj) { ca = c_walk_; cb = c_jog_; t = (v - sw) / (sj - sw); }
    else { ca = c_jog_; cb = c_sprint_; t = (v - sj) / (ss - sj); }
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    if (ca < 0) { ca = cb; t = 1.0f; }
    if (cb < 0) { cb = ca; t = 0.0f; }
    run_ = v <= sj ? t * 0.5f : 0.5f + 0.5f * t;   // for the report: 0 walk, 0.5 jog, 1 sprint
    AnimPose& A = pose_a_;
    AnimPose& B = pose_b_;
    AnimPose& P = pose_c_;
    if (c_idle_ >= 0) {
        sample(c_idle_, idle_t_, P);
    } else {
        for (size_t j = 0; j < model_->joints.size(); ++j) std::memcpy(&P.q[j * 4], model_->joints[j].q, 16);
        if (pelvis_ >= 0) std::memcpy(P.pelvis, model_->joints[size_t(pelvis_)].t, 12);
    }
    if (ca >= 0) {
        const float st = lerpf(stride(ca, 1.3f), stride(cb, 1.3f), t);
        if (in.grounded && !in.swimming) phase_ += v * dt / (st > 0.3f ? st : 0.3f);
        phase_ -= std::floor(phase_);
        sample_phase(ca, phase_, A);
        if (cb != ca && t > 0.0f) { sample_phase(cb, phase_, B); pose_blend(A, B, t, nullptr, true); }
        pose_blend(P, A, move_, nullptr, true);
    }
    // Crouched: down to the crouch's idle, and its walk by speed on its own
    // phase (a crouch's stride is not the walk's), advanced by distance.
    if (crouch_ > 0.001f && (c_crouch_idle_ >= 0 || c_crouch_fwd_ >= 0)) {
        const int a = c_crouch_idle_ >= 0 ? c_crouch_idle_ : c_crouch_fwd_;
        sample(a, idle_t_, A);
        if (c_crouch_fwd_ >= 0) {
            if (in.grounded && !in.swimming) crouch_phase_ += v * dt / stride(c_crouch_fwd_, 1.5f);
            crouch_phase_ -= std::floor(crouch_phase_);
            sample_phase(c_crouch_fwd_, crouch_phase_, B);
            pose_blend(A, B, smooth(0.1f, 0.6f, v), nullptr, true);
        }
        pose_blend(P, A, crouch_, nullptr, true);
    }
    // The air: the jump's loop from the moment the feet leave.
    if (airborne && !was_air_) air_t_ = 0.0f;
    if (airborne) air_t_ += ct;
    if (c_air_ >= 0 && air_ > 0.001f) { sample(c_air_, air_t_, A); pose_blend(P, A, air_, nullptr, true); }
    // The landing, after a real fall: played out, faded by speed (a run
    // lands into its stride).
    if (was_air_ && !airborne && in.grounded && air_t_ > 0.35f) land_t_ = 0.0f;
    was_air_ = airborne;
    if (land_t_ >= 0.0f && c_land_ >= 0) {
        land_t_ += ct;
        const float d = L.clips[size_t(c_land_)].duration;
        if (land_t_ >= d || airborne) {
            land_t_ = -1.0f;
        } else {
            sample(c_land_, land_t_, A);
            pose_blend(P, A, (1.0f - smooth(d - 0.35f, d, land_t_)) * (1.0f - smooth(0.4f, 2.0f, v)), nullptr, true);
        }
    }
    // Swimming: treading water to the stroke by speed.
    if (swim_ > 0.001f && (c_swim_idle_ >= 0 || c_swim_fwd_ >= 0)) {
        swim_t_ += ct;
        const int a = c_swim_idle_ >= 0 ? c_swim_idle_ : c_swim_fwd_;
        sample(a, swim_t_, A);
        if (c_swim_fwd_ >= 0) {
            swim_phase_ += (v > 0.5f ? v : 0.5f) * dt / stride(c_swim_fwd_, 2.9f);
            swim_phase_ -= std::floor(swim_phase_);
            sample_phase(c_swim_fwd_, swim_phase_, B);
            pose_blend(A, B, smooth(0.3f, 1.5f, v), nullptr, true);
        }
        pose_blend(P, A, swim_, nullptr, true);
    }
    // The whole body's own clip: a dodge's roll.
    if (in.body_clip && in.body_clip[0]) {
        if (body_name_ != in.body_clip) { body_name_ = in.body_clip; body_clip_ = L.find(in.body_clip); }
        body_t_ = in.body_t;
        body_w_ = (std::min)(1.0f, body_w_ + dt / 0.07f);
    } else {
        body_w_ = (std::max)(0.0f, body_w_ - dt / 0.16f);
        body_t_ += dt;
    }
    if (body_clip_ >= 0 && body_w_ > 0.0f) {
        sample(body_clip_, body_t_, A);
        pose_blend(P, A, smooth(0.0f, 1.0f, body_w_), nullptr, true);
    }
    const float arm_free = body_clip_ >= 0 ? 1.0f - body_w_ : 1.0f;   // nothing is carried upright through a roll
    // How the held item's arm carries it (ADR-025: held.hold_anim), found by
    // name once and kept; it takes the torch arm's place.
    const char* hn = in.held ? in.hold_anim : nullptr;
    if (hn && hn[0]) {
        if (hold_name_ != hn) { hold_name_ = hn; hold_clip_ = L.find(hn); }
    }
    const bool holding = hn && hn[0] && hold_clip_ >= 0;
    hold_ = approach(hold_, holding ? 1.0f : 0.0f, 6.0f, dt);
    // The torch in the right hand, over whatever the rest is doing.
    torch_ = approach(torch_, in.torch && !holding ? 1.0f : 0.0f, 6.0f, dt);
    if (c_torch_ >= 0 && torch_ > 0.001f) {
        sample(c_torch_, idle_t_, A);
        pose_blend(P, A, torch_ * arm_free, &right_arm_mask_, false);
    }
    if (hold_clip_ >= 0 && hold_ > 0.001f) {
        sample(hold_clip_, idle_t_, A);
        pose_blend(P, A, hold_ * in.hold_weight * arm_free, &right_arm_mask_, false);
    }
    // The axe: the upper body swings, the legs keep going. The clip is the
    // tool's (trigger_action), cut short where it holds more than one strike.
    const int act = action_clip_ >= 0 ? action_clip_ : c_action_;
    if (action_t_ >= 0.0f && act >= 0) {
        action_t_ += ct;
        float d = L.clips[size_t(act)].duration;
        if (action_len_ > 0.0f && action_len_ < d) d = action_len_;
        const float out = d > 0.4f ? d - 0.3f : d * 0.25f;
        if (action_t_ >= d) {
            action_t_ = -1.0f;
        } else {
            sample(act, action_t_, A);
            pose_blend(P, A, smooth(0.0f, 0.1f, action_t_) * (1.0f - smooth(out, d, action_t_)), &upper_mask_,
                       false);
        }
    }
    // ADR-025 decision 2: something in the right hand, and its fingers are
    // the fist the grip was worked out from, whatever the clip says. Most
    // clips already hold that fist; the crouch clips open the hand, and a
    // tool would float in an open palm.
    held_ = approach(held_, in.held ? 1.0f : 0.0f, 12.0f, dt);
    if (grip_ok_ && held_ > 0.001f) pose_blend(P, fist_, held_, &right_fingers_mask_, false);
    bow_ = approach(bow_, in.bow ? 1.0f : 0.0f, 12.0f, dt);
    if (grip_ok_ && bow_ > 0.001f) pose_blend(P, fist_, bow_, &left_fingers_mask_, false);
    std::memcpy(local_q_.data(), P.q.data(), P.q.size() * sizeof(float));
    std::memcpy(pelvis_t_, P.pelvis, sizeof pelvis_t_);
    pelvis_t_on_ = true;
}

// --- moves (moves.h) ----------------------------------------------------------

namespace {

float vdot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void vcross(const float a[3], const float b[3], float o[3]) {
    const float r[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    std::memcpy(o, r, sizeof r);
}
float vnorm(float v[3]) {
    const float l = std::sqrt(vdot(v, v));
    if (l > 1e-7f) for (int k = 0; k < 3; ++k) v[k] /= l;
    return l;
}
// v less its part along unit n, made unit; false if there is nothing left.
bool vsquare(float v[3], const float n[3]) {
    const float d = vdot(v, n);
    for (int k = 0; k < 3; ++k) v[k] -= d * n[k];
    return vnorm(v) > 1e-4f;
}
// The rotation whose columns are x, y, z.
void axes_to_q(const float x[3], const float y[3], const float z[3], float q[4]) {
    const float m[12] = {x[0], y[0], z[0], 0, x[1], y[1], z[1], 0, x[2], y[2], z[2], 0};
    mat_to_q(m, q);
}
// The rotation taking the frame (d0, n0) to (d1, n1): directions, and hinges
// near square to them.
void frame_to_frame(const float d0[3], const float n0[3], const float d1[3], const float n1[3], float q[4]) {
    float a[3], b[3], c[3], qa[4], qb[4], inv[4];
    std::memcpy(a, n0, sizeof a);
    vsquare(a, d0);
    vcross(d0, a, c);
    axes_to_q(d0, a, c, qa);
    std::memcpy(b, n1, sizeof b);
    vsquare(b, d1);
    vcross(d1, b, c);
    axes_to_q(d1, b, c, qb);
    qconj(qa, inv);
    qmul(qb, inv, q);
}
// Two bones from `a` to `b` bending towards `pole`: the middle joint.
// Returns how far b lay past the full stretch, which `end` stops at.
float two_bone(const float a[3], const float b[3], float l1, float l2, const float pole[3], float mid[3], float end[3],
               float bend[3]) {
    float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const float want = vnorm(d), most = 0.998f * (l1 + l2), least = std::fabs(l1 - l2) + 0.02f;
    const float l = want > most ? most : (want < least ? least : want);
    std::memcpy(bend, pole, 12);
    if (!vsquare(bend, d)) { bend[0] = 0.0f; bend[1] = 0.0f; bend[2] = 1.0f; vsquare(bend, d); }
    const float x = (l1 * l1 - l2 * l2 + l * l) / (2.0f * l);
    const float h2 = l1 * l1 - x * x, h = h2 > 0.0f ? std::sqrt(h2) : 0.0f;
    for (int k = 0; k < 3; ++k) { mid[k] = a[k] + d[k] * x + bend[k] * h; end[k] = a[k] + d[k] * l; }
    return want > most ? want - most : 0.0f;
}

// The arm the moves were written on (the male pack's), shoulder to wrist: the
// hands' places scale with the arm of whoever makes them.
const float kMoveArm = 0.4947f;

const float kWristMin = 0.873f;    // a fist's handle comes no nearer the forearm's line than 50 degrees;
const float kWristMax = 1.920f;    // nor further round than 110. The rest is the thing leaning in the fist.

}  // namespace

void CharacterAnimator::joint_q(int j, float q[4]) const { mat_to_q(&global_m_[size_t(j) * 12], q); }
void CharacterAnimator::joint_p(int j, float p[3]) const {
    const float* g = &global_m_[size_t(j) * 12];
    p[0] = g[3]; p[1] = g[7]; p[2] = g[11];
}

void CharacterAnimator::turn_joint(int j, const float q_model[4]) {
    if (j < 0) return;
    float g[4], w[4];
    joint_q(j, g);
    qmul(q_model, g, w);
    set_joint(j, w);
}

void CharacterAnimator::set_joint(int j, const float q_model[4]) {
    if (j < 0) return;
    const int p = model_->joints[size_t(j)].parent;
    float g[4], inv[4];
    if (p >= 0) joint_q(p, g);
    else mat_to_q(model_->root, g);
    qconj(g, inv);
    qmul(inv, q_model, &local_q_[size_t(j) * 4]);
    qnorm(&local_q_[size_t(j) * 4]);
    finish_globals();
}

// Shoulder, elbow and wrist for a hand JOINT at `target`. The elbow is a hinge:
// both bones turn with its plane, and what roll the hand still wants is shared
// between the forearm and the wrist, so neither twists like a sweet's wrapper.
void CharacterAnimator::solve_arm(int s, const float target[3], const float pole[3], const float* hand_q,
                                  float roll_share) {
    const CharacterModel& M = *model_;
    const int ju = upper_[s], jl = lower_[s], jh = hand_[s];
    const float *ru = M.joints[size_t(ju)].rest_p, *rl = M.joints[size_t(jl)].rest_p, *rh = M.joints[size_t(jh)].rest_p;
    float d0[3], d1[3], a[3], mid[3], end[3], bend[3];
    for (int k = 0; k < 3; ++k) { d0[k] = rl[k] - ru[k]; d1[k] = rh[k] - rl[k]; }
    const float l1 = vnorm(d0), l2 = vnorm(d1);
    joint_p(ju, a);
    const float past = two_bone(a, target, l1, l2, pole, mid, end, bend);
    float u[3], f[3], n[3], q[4], o[4];
    for (int k = 0; k < 3; ++k) { u[k] = mid[k] - a[k]; f[k] = end[k] - mid[k]; }
    vnorm(u);
    vnorm(f);
    float line[3] = {end[0] - a[0], end[1] - a[1], end[2] - a[2]};
    vnorm(line);
    vcross(bend, line, n);
    vnorm(n);
    const float hinge[3] = {0.0f, s == 1 ? 1.0f : -1.0f, 0.0f};   // the T-pose, palms down
    frame_to_frame(d0, hinge, u, n, q);
    qmul(q, M.joints[size_t(ju)].rest_q, o);
    set_joint(ju, o);
    float ql[4], natural[4];
    frame_to_frame(d1, hinge, f, n, ql);
    qmul(ql, M.joints[size_t(jh)].rest_q, natural);
    float roll = 0.0f;
    if (hand_q) {
        float inv[4], rel[4];
        qconj(natural, inv);
        qmul(hand_q, inv, rel);
        roll = 2.0f * std::atan2(vdot(rel, f), rel[3]);
        if (roll > kPi) roll -= 2.0f * kPi;
        if (roll < -kPi) roll += 2.0f * kPi;
    }
    float t[4];
    qaxis(f, roll * roll_share, t);
    qmul(t, ql, q);
    qmul(q, M.joints[size_t(jl)].rest_q, o);
    set_joint(jl, o);
    set_joint(jh, hand_q ? hand_q : natural);
    if (s == 1) {
        mv_report_.reach_short = past;
        const float c = -vdot(u, f);
        mv_report_.elbow_deg = std::acos(c < -1.0f ? -1.0f : (c > 1.0f ? 1.0f : c)) * 57.29578f;
        mv_report_.roll_deg = roll * 57.29578f;
    }
}

void CharacterAnimator::world_of(const float H[12], const float feet[3], float yaw, float out[12]) const {
    const float k = scale_, cs = std::cos(yaw) * k, sn = std::sin(yaw) * k;
    const float W[12] = {cs, 0, sn, feet[0], 0, k, 0, feet[1] - k * drop_, -sn, 0, cs, feet[2]};
    for (int r = 0; r < 3; ++r)
        for (int q = 0; q < 4; ++q)
            out[r * 4 + q] = W[r * 4] * H[q] + W[r * 4 + 1] * H[4 + q] + W[r * 4 + 2] * H[8 + q] + (q == 3 ? W[r * 4 + 3] : 0.0f);
}
bool CharacterAnimator::bow_matrix(const float feet[3], float yaw, float brace_m, bool drawing, float bow[12], float nock[12]) const {
    if (!model_ || !grip_ok_ || hand_[0] < 0 || hand_[1] < 0) return false;
    for (int j : left_loop_) if (j < 0) return false;
    float c[3] = {0, 0, 0}, y[3], z[3], h[3], p[3], q[3];
    for (int j : left_loop_) { joint_p(j, p); for (int k = 0; k < 3; ++k) c[k] += p[k] / 8.0f; }
    // Across the fist: up on the thumb's side, its back the way the knuckles point.
    joint_p(left_loop_[0], p);
    joint_p(left_loop_[6], q);
    for (int k = 0; k < 3; ++k) y[k] = p[k] - q[k];
    joint_p(hand_[0], h);
    joint_p(left_loop_[2], p);
    for (int k = 0; k < 3; ++k) z[k] = p[k] - h[k];
    vnorm(y);
    if (!vsquare(z, y)) return false;
    // Up, it is square to the arrow: from the string hand through this one, canted
    // a little as an archer holds it.
    float r[3];
    const float* G = &global_m_[size_t(hand_[1]) * 12];
    for (int k = 0; k < 3; ++k) r[k] = G[k * 4] * grip_[3] + G[k * 4 + 1] * grip_[7] + G[k * 4 + 2] * grip_[11] + G[k * 4 + 3];
    const float u = smooth(0.0f, 1.0f, bow_up_);
    float to[3] = {c[0] - r[0], c[1] - r[1], c[2] - r[2]};
    const float apart = vnorm(to);
    if (u > 0.0f && apart > 0.05f) {
        const float up[3] = {-0.18f, 1.0f, 0.0f};
        for (int k = 0; k < 3; ++k) { z[k] += (to[k] - z[k]) * u; y[k] += (up[k] - y[k]) * u; }
        vnorm(z);
        if (!vsquare(y, z)) return false;
    }
    float x[3];
    vcross(y, z, x);
    float H[12] = {x[0], y[0], z[0], c[0], x[1], y[1], z[1], c[1], x[2], y[2], z[2], c[2]};
    world_of(H, feet, yaw, bow);
    if (drawing) {
        float back = 0.0f;
        for (int k = 0; k < 3; ++k) back += (c[k] - r[k]) * z[k];
        back = (std::max)(0.0f, (std::min)(back, 0.8f) - brace_m);
        for (int k = 0; k < 3; ++k) H[k * 4 + 3] -= z[k] * back;
    }
    world_of(H, feet, yaw, nock);
    return true;
}
bool CharacterAnimator::shield_matrix(const float feet[3], float yaw, bool on_back, float out[12]) const {
    if (!model_ || lower_[0] < 0 || hand_[0] < 0 || spine_[2] < 0) return false;
    float c[3], n[3], y[3] = {0.0f, 1.0f, 0.0f};
    const float ahead[3] = {0.0f, 0.0f, 1.0f}, X[3] = {1.0f, 0.0f, 0.0f};
    if (on_back) {
        // As the top of the spine has turned from its rest.
        float q[4], inv[4], t[4], o[3];
        joint_q(spine_[2], q);
        qconj(model_->joints[size_t(spine_[2])].rest_q, inv);
        qmul(q, inv, t);
        const float back[3] = {0.0f, 0.0f, -1.0f}, off[3] = {0.0f, -0.02f, -0.185f};
        qrot(t, back, n);
        qrot(t, y, y);
        qrot(t, off, o);
        joint_p(spine_[2], c);
        for (int k = 0; k < 3; ++k) c[k] += o[k];
    } else {
        float e[3], h[3], f[3];
        joint_p(lower_[0], e);
        joint_p(hand_[0], h);
        for (int k = 0; k < 3; ++k) f[k] = h[k] - e[k];
        vnorm(f);
        // Square to the forearm, as near as that goes to out from the left side (+X)
        // or, held up, to straight ahead: a forearm rolls that far by itself.
        const float u = smooth(0.0f, 1.0f, shield_up_);
        for (int k = 0; k < 3; ++k) n[k] = X[k] * (1.0f - u) + ahead[k] * u + (k == 0 ? 0.15f * u : 0.0f);
        if (!vsquare(n, f)) { std::memcpy(n, X, sizeof n); vsquare(n, f); }
        for (int k = 0; k < 3; ++k) c[k] = e[k] + (h[k] - e[k]) * 0.62f + n[k] * 0.06f;
    }
    if (!vsquare(y, n)) { std::memcpy(y, ahead, sizeof y); vsquare(y, n); }
    float x[3];
    vcross(y, n, x);
    const float H[12] = {x[0], y[0], n[0], c[0], x[1], y[1], n[1], c[1], x[2], y[2], n[2], c[2]};
    world_of(H, feet, yaw, out);
    return true;
}

void CharacterAnimator::apply_move(const LocomotionInput& in) {
    const float before = mv_w_;
    if (in.move) {
        if (in.move != mv_ || in.move_u < mv_u_ - 0.5f) {
            // Out of one move straight into another: cross from where it was.
            mv_mix_ = (mv_ && before > 0.05f && mv_last_.size() == local_q_.size()) ? 1.0f : 0.0f;
        }
        mv_ = in.move;
        mv_u_ = in.move_u;
        mv_pitch_ = in.aim_pitch;
        mv_mid_ = in.held_mid;
        mv_w_ = (std::min)(1.0f, mv_w_ + in.dt / 0.09f);
    } else {
        mv_w_ = (std::max)(0.0f, mv_w_ - in.dt / 0.22f);
    }
    mv_mix_ = (std::max)(0.0f, mv_mix_ - in.dt / 0.14f);
    bow_up_ = in.bow_up ? (std::min)(1.0f, bow_up_ + in.dt / 0.12f) : (std::max)(0.0f, bow_up_ - in.dt / 0.25f);
    shield_up_ = in.shield_up ? (std::min)(1.0f, shield_up_ + in.dt / 0.12f) : (std::max)(0.0f, shield_up_ - in.dt / 0.22f);
    item_q_[0] = item_q_[1] = item_q_[2] = 0.0f;
    item_q_[3] = 1.0f;
    item_t_[0] = item_t_[1] = item_t_[2] = 0.0f;
    mv_report_ = MoveReport();
    if (!mv_ || mv_w_ <= 0.0f || !lib_ || !grip_ok_ || pelvis_ < 0 || upper_[0] < 0 || upper_[1] < 0 || lower_[0] < 0 ||
        lower_[1] < 0 || hand_[0] < 0)
        return;
    const Move& V = *mv_;
    const float w = smooth(0.0f, 1.0f, mv_w_), rad = kPi / 180.0f;
    mv_report_.weight = w;
    // [right, up, forward] to model space (left is +X).
    auto vec = [&](int c, float o[3], const float def[3]) {
        float x[3] = {def[0], def[1], def[2]};
        V.track[c].eval(mv_u_, x);
        o[0] = -x[0]; o[1] = x[1]; o[2] = x[2];
    };
    auto val = [&](int c) { return V.value(c, mv_u_); };
    const float zero[3] = {0, 0, 0}, ahead[3] = {0, 0, 1}, X[3] = {1, 0, 0}, Y[3] = {0, 1, 0}, Z[3] = {0, 0, 1};
    const std::vector<float> base = local_q_;
    // THE LEGS ARE THE MOVE'S ONLY STANDING STILL: walking keeps its own.
    const float stand = (1.0f - move_) * (1.0f - air_) * (1.0f - swim_) * (1.0f - crouch_);
    const bool legs = stand > 0.001f && thigh_[0] >= 0 && thigh_[1] >= 0 && calf_[0] >= 0 && calf_[1] >= 0 && foot_[0] >= 0 &&
                      foot_[1] >= 0 && ball_[0] >= 0 && ball_[1] >= 0;
    float ankle[2][3], fq[2][4], knee[2][3];
    for (int s = 0; legs && s < 2; ++s) {
        joint_p(foot_[s], ankle[s]);
        joint_q(foot_[s], fq[s]);
        float hip[3], kn[3], line[3];
        joint_p(thigh_[s], hip);
        joint_p(calf_[s], kn);
        for (int k = 0; k < 3; ++k) { line[k] = ankle[s][k] - hip[k]; knee[s][k] = kn[k] - hip[k]; }
        vnorm(line);
        if (!vsquare(knee[s], line)) std::memcpy(knee[s], Z, 12);
        // Bent, a knee goes over its toes.
        for (int k = 0; k < 3; ++k) knee[s][k] = 0.3f * knee[s][k] + ahead[k];
        const float heel = val(s == 0 ? kMvHeelL : kMvHeelR) * rad * stand;
        float q[4], ball[3], r[3], off[3];
        qaxis(X, heel, q);
        joint_p(ball_[s], ball);
        for (int k = 0; k < 3; ++k) r[k] = ankle[s][k] - ball[k];
        qrot(q, r, r);
        vec(s == 0 ? kMvFootL : kMvFootR, off, zero);
        for (int k = 0; k < 3; ++k) ankle[s][k] = ball[k] + r[k] + off[k] * stand;
        qmul(q, fq[s], fq[s]);
    }
    // The trunk: the hips, then the spine's three joints a third each, then
    // the neck and head back again to keep the eyes on the mark.
    float off[3], q[4], r[4], o[4];
    vec(kMvPelvis, off, zero);
    for (int k = 0; k < 3; ++k) pelvis_offset_[k] = off[k] * stand * w;
    finish_globals();
    const float hips = legs ? val(kMvHips) * stand : 0.0f;
    qaxis(Y, hips * rad, q);
    turn_joint(pelvis_, q);
    // The look comes in over the wind-up and goes with the recovery: all at once
    // it swung a spear's point 40 degrees in a twentieth of a second.
    const float pitch = (mv_pitch_ < -1.2f ? -1.2f : (mv_pitch_ > 1.2f ? 1.2f : mv_pitch_)) *
                        smooth(-1.0f, -0.4f, mv_u_) * (1.0f - smooth(0.4f, 1.0f, mv_u_));
    const float twist = val(kMvTwist) + (V.track[kMvHips].has() ? (val(kMvHips) - hips) * 0.6f : 0.0f);
    const float lean = val(kMvLean) * rad - 0.35f * pitch;
    qaxis(Y, twist * rad / 3.0f, q);
    qaxis(X, lean / 3.0f, r);
    qmul(q, r, o);
    qaxis(Z, val(kMvSide) * rad / 3.0f, r);
    qmul(o, r, q);
    for (int k = 0; k < 3; ++k) turn_joint(spine_[k], q);
    qaxis(X, -0.35f * (lean + 0.35f * pitch) - 0.2f * pitch, r);
    qaxis(Y, -0.42f * (twist + hips) * rad, q);
    qmul(q, r, o);
    turn_joint(neck_, o);
    turn_joint(head_, o);
    // The arms are placed from the middle of the shoulders, along the body's
    // own axes, and turned up or down with the look.
    float sl[3], sr[3], mid[3], up[4];
    joint_p(upper_[0], sl);
    joint_p(upper_[1], sr);
    for (int k = 0; k < 3; ++k) mid[k] = 0.5f * (sl[k] + sr[k]);
    qaxis(X, -pitch, up);
    float arm = 0.0f;
    for (int j : {lower_[1], hand_[1]}) {
        const float *a = model_->joints[size_t(j)].rest_p, *b = model_->joints[size_t(model_->joints[size_t(j)].parent)].rest_p;
        arm += std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
    }
    mv_report_.arm = arm;
    const float size = arm / kMoveArm;
    {
        float sh[3] = {0, 0, 0};
        V.track[kMvShoulder].eval(mv_u_, sh);
        qaxis(Y, sh[0] * rad, q);
        qaxis(Z, -sh[1] * rad, r);
        qmul(q, r, o);
        turn_joint(clav_[1], o);
    }
    if (V.track[kMvOffHand].has()) {
        float at[3], pole[3];
        const float out[3] = {-0.5f, -0.6f, -1.0f};
        vec(kMvOffHand, at, zero);
        vec(kMvOffElbow, pole, out);
        qrot(up, at, at);
        for (int k = 0; k < 3; ++k) at[k] = at[k] * size + mid[k];
        solve_arm(0, at, pole, nullptr, 0.0f);
    }
    {
        float fist[3], pole[3], point[3], thumb[3], a[3];
        const float out[3] = {0.4f, -0.6f, -1.0f};
        vec(kMvHand, fist, zero);
        vec(kMvElbow, pole, out);
        const bool has_thumb = V.track[kMvThumb].has(), has_point = V.track[kMvPoint].has();
        vec(kMvPoint, point, ahead);
        vec(kMvThumb, thumb, ahead);
        if (!has_thumb) std::memcpy(thumb, point, sizeof thumb);
        qrot(up, fist, fist);
        qrot(up, point, point);
        qrot(up, thumb, thumb);
        vnorm(point);
        vnorm(thumb);
        for (int k = 0; k < 3; ++k) fist[k] = fist[k] * size + mid[k];
        joint_p(upper_[1], a);
        // The hand's turn depends on the forearm's line and the forearm's on
        // where the wrist is, so a few times round.
        const CharacterModel& M = *model_;
        float l1v[3], l2v[3];
        for (int k = 0; k < 3; ++k) {
            l1v[k] = M.joints[size_t(lower_[1])].rest_p[k] - M.joints[size_t(upper_[1])].rest_p[k];
            l2v[k] = M.joints[size_t(hand_[1])].rest_p[k] - M.joints[size_t(lower_[1])].rest_p[k];
        }
        const float l1 = std::sqrt(vdot(l1v, l1v)), l2 = std::sqrt(vdot(l2v, l2v));
        float wrist[3], hq[4], sq[4], gq[4], ginv[4], el[3], end[3], bend[3];
        std::memcpy(wrist, fist, sizeof wrist);
        mat_to_q(grip_, gq);
        qconj(gq, ginv);
        const float gp[3] = {grip_[3], grip_[7], grip_[11]};
        for (int it = 0; it < 6; ++it) {
            two_bone(a, wrist, l1, l2, pole, el, end, bend);
            float f[3] = {end[0] - el[0], end[1] - el[1], end[2] - el[2]};
            vnorm(f);
            // The fist's handle: as near the thumb's direction as a wrist goes.
            float y[3], z[3], x[3], side[3];
            std::memcpy(side, thumb, sizeof side);
            if (!vsquare(side, f)) { std::memcpy(side, Y, 12); vsquare(side, f); }
            const float c = vdot(thumb, f);
            float ang = std::acos(c < -1.0f ? -1.0f : (c > 1.0f ? 1.0f : c));
            ang = ang < kWristMin ? kWristMin : (ang > kWristMax ? kWristMax : ang);
            for (int k = 0; k < 3; ++k) y[k] = f[k] * std::cos(ang) + side[k] * std::sin(ang);
            std::memcpy(z, f, sizeof z);
            vsquare(z, y);
            vcross(y, z, x);
            axes_to_q(x, y, z, sq);
            qmul(sq, ginv, hq);
            float g[3];
            qrot(hq, gp, g);
            for (int k = 0; k < 3; ++k) wrist[k] = fist[k] - g[k];
        }
        solve_arm(1, wrist, pole, hq, 0.55f);
        // ... and the thing in it: along `point`, whatever the fist could do.
        if (has_point) {
            float sy[3], sz[3], ix[3], iz[3], iq[4], inv[4];
            qrot(sq, Y, sy);
            qrot(sq, Z, sz);
            std::memcpy(iz, sz, sizeof iz);
            if (!vsquare(iz, point)) { qrot(sq, X, iz); vsquare(iz, point); }
            vcross(point, iz, ix);
            axes_to_q(ix, point, iz, iq);
            qconj(sq, inv);
            qmul(inv, iq, item_q_);
            float along[3];
            qrot(item_q_, Y, along);
            const float slide = -val(kMvBalance) * mv_mid_;
            const float id[4] = {0, 0, 0, 1};
            qnlerp(id, item_q_, w, item_q_);
            for (int k = 0; k < 3; ++k) item_t_[k] = along[k] * slide * w;
            const float c = std::fabs(vdot(sy, point));
            mv_report_.tilt_deg = std::acos(c > 1.0f ? 1.0f : c) * 57.29578f;
        }
    }
    for (int s = 0; legs && s < 2; ++s) {
        float hip[3], kn[3], end[3], bend[3], cur[3], want[3];
        const CharacterModel& M = *model_;
        float a1[3], a2[3];
        for (int k = 0; k < 3; ++k) {
            a1[k] = M.joints[size_t(calf_[s])].rest_p[k] - M.joints[size_t(thigh_[s])].rest_p[k];
            a2[k] = M.joints[size_t(foot_[s])].rest_p[k] - M.joints[size_t(calf_[s])].rest_p[k];
        }
        joint_p(thigh_[s], hip);
        const float past = two_bone(hip, ankle[s], std::sqrt(vdot(a1, a1)), std::sqrt(vdot(a2, a2)), knee[s], kn, end, bend);
        mv_report_.foot_short = (std::max)(mv_report_.foot_short, past);
        joint_p(calf_[s], cur);
        for (int k = 0; k < 3; ++k) { cur[k] -= hip[k]; want[k] = kn[k] - hip[k]; }
        vnorm(cur);
        vnorm(want);
        qarc(cur, want, q);
        turn_joint(thigh_[s], q);
        float kp[3];
        joint_p(calf_[s], kp);
        joint_p(foot_[s], cur);
        for (int k = 0; k < 3; ++k) { cur[k] -= kp[k]; want[k] = end[k] - kp[k]; }
        vnorm(cur);
        vnorm(want);
        qarc(cur, want, q);
        turn_joint(calf_[s], q);
        set_joint(foot_[s], fq[s]);
        qaxis(X, -val(s == 0 ? kMvHeelL : kMvHeelR) * rad * stand, q);
        turn_joint(ball_[s], q);
    }
    if (mv_mix_ > 0.0f) {
        const float m = smooth(0.0f, 1.0f, mv_mix_);
        for (size_t j = 0; j < upper_mask_.size(); ++j)
            if (upper_mask_[j]) qnlerp(&local_q_[j * 4], &mv_last_[j * 4], m, &local_q_[j * 4]);
    }
    mv_last_ = local_q_;
    for (size_t j = 0; j < base.size() / 4; ++j) qnlerp(&base[j * 4], &local_q_[j * 4], w, &local_q_[j * 4]);
    finish_globals();
    const float* G = &global_m_[size_t(hand_[1]) * 12];
    for (int k = 0; k < 3; ++k)
        mv_report_.fist[k] = G[k * 4] * grip_[3] + G[k * 4 + 1] * grip_[7] + G[k * 4 + 2] * grip_[11] + G[k * 4 + 3];
}

// A GOAT'S LEG UNDER A MAN'S CLIP (CharacterModel::Digitigrade). The hoof goes
// where that foot's ball is, which is what the clip keeps still on the ground;
// the cannon follows about half of the foot's pitch, so the hock closes as the
// heel would have lifted; thigh and shank reach the hock from the hip. Where
// they cannot, the cannon stands up towards the hip until they can, so the hoof
// is never pulled off its mark by a long stride.
void CharacterAnimator::solve_digitigrade() {
    if (!model_ || !model_->digi.on) return;
    const CharacterModel& M = *model_;
    const CharacterModel::Digitigrade& D = M.digi;
    const float X[3] = {1, 0, 0}, id[4] = {0, 0, 0, 1};
    for (int s = 0; s < 2; ++s) {
        if (thigh_[s] < 0 || calf_[s] < 0 || foot_[s] < 0 || ball_[s] < 0) return;
        const float mx = s == 0 ? 1.0f : -1.0f;
        auto rest = [&](const float a[3], const float b[3], float o[3]) {   // a to b, on this side
            o[0] = mx * (b[0] - a[0]); o[1] = b[1] - a[1]; o[2] = b[2] - a[2];
        };
        auto turned = [&](int j, float o[4]) {      // a joint's turn from its rest
            float g[4], inv[4];
            joint_q(j, g);
            qconj(M.joints[size_t(j)].rest_q, inv);
            qmul(g, inv, o);
        };
        float hip[3], hk[3], ha[3], hb[3], qf[4], qb[4], r[3], v[3];
        joint_p(thigh_[s], hip);
        joint_p(calf_[s], hk);
        joint_p(foot_[s], ha);
        joint_p(ball_[s], hb);
        turned(foot_[s], qf);
        turned(ball_[s], qb);
        // The hoof, turning about the ball as the toes do.
        const float* br = M.joints[size_t(ball_[s])].rest_p;
        const float from_ball[3] = {mx * D.hoof[0] - br[0], D.hoof[1] - br[1], D.hoof[2] - br[2]};
        qrot(qb, from_ball, v);
        float hoof[3], fet[3];
        for (int k = 0; k < 3; ++k) hoof[k] = hb[k] + v[k];
        rest(D.hoof, D.fetlock, r);
        qrot(qb, r, v);
        for (int k = 0; k < 3; ++k) fet[k] = hoof[k] + v[k];
        // The cannon.
        float d1[3], d2[3], d3[3], up[3], qc[4];
        rest(D.hip, D.knee, d1);
        rest(D.knee, D.hock, d2);
        rest(D.hock, D.fetlock, d3);
        const float l1 = vnorm(d1), l2 = vnorm(d2), l3 = vnorm(d3);
        qnlerp(id, qf, 0.55f, qc);
        const float back[3] = {-d3[0], -d3[1], -d3[2]};
        qrot(qc, back, up);
        float to_hip[3] = {hip[0] - fet[0], hip[1] - fet[1], hip[2] - fet[2]}, away[3];
        vnorm(to_hip);
        for (int k = 0; k < 3; ++k) away[k] = -to_hip[k];
        const float most = 0.985f * (l1 + l2), least = std::fabs(l1 - l2) + 0.16f;
        float hock[3], dir[3];
        auto place = [&](const float* target, float t) {
            for (int k = 0; k < 3; ++k) dir[k] = up[k] + (target ? (target[k] - up[k]) * t : 0.0f);
            vnorm(dir);
            float l = 0.0f;
            for (int k = 0; k < 3; ++k) { hock[k] = fet[k] + dir[k] * l3; l += (hock[k] - hip[k]) * (hock[k] - hip[k]); }
            return std::sqrt(l);
        };
        const float l = place(nullptr, 0.0f);
        if (l > most || l < least) {
            const float* target = l > most ? to_hip : away;
            float a = 0.0f, b = l > most ? 1.0f : 0.45f;
            for (int it = 0; it < 12; ++it) {
                const float t = 0.5f * (a + b), x = place(target, t);
                if (l > most ? x > most : x < least) a = t; else b = t;
            }
            place(target, b);
        }
        // Thigh and shank, the knee the way the man's bends.
        float line[3], pole[3], knee[3], end[3], bend[3], n[3], pelvis_q[4];
        const float ahead[3] = {0, 0, 1};
        for (int k = 0; k < 3; ++k) { line[k] = ha[k] - hip[k]; pole[k] = hk[k] - hip[k]; }
        vnorm(line);
        if (!vsquare(pole, line)) pole[0] = pole[1] = pole[2] = 0.0f;
        turned(pelvis_, pelvis_q);
        qrot(pelvis_q, ahead, v);
        for (int k = 0; k < 3; ++k) pole[k] = pole[k] + 0.6f * v[k];
        hoof_short_[s] = two_bone(hip, hock, l1, l2, pole, knee, end, bend);
        float b1[3], b2[3], b3[3], q[4];
        for (int k = 0; k < 3; ++k) { b1[k] = knee[k] - hip[k]; b2[k] = end[k] - knee[k]; b3[k] = fet[k] - end[k]; line[k] = end[k] - hip[k]; }
        vnorm(b1);
        vnorm(b2);
        vnorm(b3);
        vnorm(line);
        vcross(bend, line, n);
        auto put = [&](int j, const float d0[3], const float d[3], const float at[3]) {
            frame_to_frame(d0, X, d, n, q);
            float m[9];
            q_to_mat(q, m);
            float* g = &global_m_[size_t(j) * 12];
            for (int row = 0; row < 3; ++row) {
                for (int c = 0; c < 3; ++c) g[row * 4 + c] = m[row * 3 + c];
                g[row * 4 + 3] = at[row];
            }
        };
        put(thigh_[s], d1, b1, hip);
        put(calf_[s], d2, b2, knee);
        put(foot_[s], d3, b3, end);
        float m[9];
        q_to_mat(qb, m);
        float* g = &global_m_[size_t(ball_[s]) * 12];
        for (int row = 0; row < 3; ++row) {
            for (int c = 0; c < 3; ++c) g[row * 4 + c] = m[row * 3 + c];
            g[row * 4 + 3] = end[row] + b3[row] * l3;
        }
        for (int k = 0; k < 3; ++k) hoof_[s][k] = hoof[k];
    }
}

bool CharacterAnimator::hoof(int s, float out[3], float& shortfall) const {
    if (!model_ || !model_->digi.on || s < 0 || s > 1) return false;
    std::memcpy(out, hoof_[s], sizeof hoof_[s]);
    shortfall = hoof_short_[s];
    return true;
}

// The fallback when there is no animation library: a gait from tables.
void CharacterAnimator::pose_procedural(const LocomotionInput& in) {
    const float dt = in.dt;
    const bool ground = in.grounded && !in.swimming;
    // The gait advances by distance: one cycle (two steps) is 1.4 m walking,
    // 4.2 m running, so a foot on the ground moves with the ground.
    const float cycle = lerpf(1.4f, 4.2f, run_);
    if (ground) phase_ += in.speed * dt / cycle;
    else if (in.swimming) phase_ += dt * 0.45f;
    phase_ -= std::floor(phase_);

    const float X[3] = {1, 0, 0}, Y[3] = {0, 1, 0}, Z[3] = {0, 0, 1};
    const float mv = move_, rn = run_, ai = air_, sw = swim_;
    const float still = (1.0f - mv) * (1.0f - ai) * (1.0f - sw);
    const float deg = kPi / 180.0f;
    float q[4], r[4], o[4];

    // The legs by percent of the cycle from that foot's heel strike, as gait
    // labs tabulate them (Winter's walking; Novacheck's running): hip
    // flexion, knee flexion and ankle plantarflexion, in degrees. The left
    // heel strikes at phase 0, the right at 0.5.
    float hip[2], knee[2], ankle[2];
    for (int s = 0; s < 2; ++s) {
        const float g = phase_ + 0.5f * float(s);
        hip[s] = lerpf(gait_curve(kWalkHip, g), gait_curve(kRunHip, g), rn) * deg;
        knee[s] = lerpf(gait_curve(kWalkKnee, g), gait_curve(kRunKnee, g), rn) * deg;
        ankle[s] = lerpf(gait_curve(kWalkAnkle, g), gait_curve(kRunAnkle, g), rn) * deg;
    }
    const float hip_mid = lerpf(8.0f, 15.0f, rn) * deg, hip_amp = lerpf(18.0f, 28.0f, rn) * deg;
    const float twist = (hip[0] - hip[1]) / (2.0f * hip_amp);   // +1: left leg forward

    // Hips and spine: twist against each other, lean into the speed, breathe.
    const float lean = mv * lerpf(0.04f, 0.22f, rn) + ai * 0.06f;
    const float breathe = 0.018f * std::sin(in.time * 1.7f) * still;
    if (pelvis_ >= 0) { qaxis(Y, -0.10f * mv * twist, q); apply(pelvis_, q); }
    for (int k = 0; k < 3; ++k) {
        if (spine_[k] < 0) continue;
        qaxis(X, lean / 3.0f + (k == 1 ? breathe : 0.0f), q);
        qaxis(Y, (k == 2 ? 0.16f : 0.03f) * mv * twist, r);
        qmul(r, q, o);
        apply(spine_[k], o);
    }
    // Keep the gaze level over the lean.
    if (neck_ >= 0) { qaxis(X, -0.6f * lean, q); apply(neck_, q); }

    for (int s = 0; s < 2; ++s) {
        const float sgn = s == 0 ? 1.0f : -1.0f;  // left is +X
        const float ts = 2.0f * kPi * phase_ + float(s) * kPi;
        // About +X a positive angle swings a downward limb BACK, bends a knee
        // and tips a forward-pointing foot's toes DOWN: hip flexion is the
        // negative of it.
        const float hip_swim = -0.25f - 0.35f * std::sin(ts);
        const float knee_swim = 0.6f + 0.35f * std::cos(ts);
        const float th_rot = -mv * hip[s] + ai * (s == 0 ? -0.8f : -0.45f) + sw * hip_swim;
        const float kn_rot = mv * knee[s] + ai * (s == 0 ? 1.1f : 0.7f) + sw * knee_swim + still * 0.03f;
        const float an_rot = mv * ankle[s] + ai * 0.25f + sw * 0.4f;
        qaxis(X, th_rot, q); apply(thigh_[s], q);
        qaxis(X, kn_rot, q); apply(calf_[s], q);
        qaxis(X, an_rot, q); apply(foot_[s], q);

        // The shoulders settle a little out of the T-pose's square.
        if (clav_[s] >= 0) { qaxis(Z, -sgn * 0.12f, q); apply(clav_[s], q); }
        // Arms: down from the T-pose (or half up, in the air), then swung
        // about the lateral axis with the OTHER leg's hip.
        if (upper_[s] >= 0) {
            float base[4];
            qnlerp(arm_down_[s], arm_half_[s], ai, base);
            const float fwd = (hip[1 - s] - hip_mid) * lerpf(0.8f, 1.1f, rn);
            const float arm_swing = -mv * fwd + ai * -0.35f;
            qaxis(X, arm_swing, q);
            qmul(q, base, o);
            // Treading water: the arms out and sweeping fore and aft.
            if (sw > 0.0f) {
                float tread[4], sweep[4], t2[4];
                qnlerp(arm_down_[s], arm_half_[s], 0.75f, tread);
                qaxis(Y, sgn * (0.2f + 0.55f * std::sin(in.time * 2.4f)), sweep);
                qmul(sweep, tread, t2);
                qnlerp(o, t2, sw, o);
            }
            apply(upper_[s], o);
        }
        // The elbow flexes about +Y in the T-pose (palms down): forward is
        // -Y for the left forearm (+X) and +Y for the right. Walking, a
        // little more on the forward swing.
        const float fwd_share = 0.5f + 0.5f * (hip[1 - s] - hip_mid) / hip_amp;
        const float elbow = 0.18f * still + mv * lerpf(0.30f + 0.25f * fwd_share, 1.45f, rn) + ai * 0.7f + sw * 0.5f;
        qaxis(Y, -sgn * elbow, q); apply(lower_[s], q);
        // A relaxed hand: fingers curled towards the palm (-Y), more running.
        const float curl = lerpf(0.28f, 0.55f, rn * mv);
        qaxis(Z, -sgn * curl, q);
        for (int f : fingers_[s]) apply(f, q);
        qaxis(Z, -sgn * 0.15f, q);
        for (int f : thumbs_[s]) apply(f, q);
    }
}

void CharacterAnimator::finish_globals() {
    const CharacterModel& M = *model_;
    float root_q[4];
    mat_to_q(M.root, root_q);
    std::vector<float> gq(M.joints.size() * 4), gp(M.joints.size() * 3);
    for (size_t j = 0; j < M.joints.size(); ++j) {
        const CharacterJoint& J = M.joints[j];
        float* q = &gq[j * 4];
        float* p = &gp[j * 3];
        const float* jt = (int(j) == pelvis_ && pelvis_t_on_) ? pelvis_t_ : J.t;
        if (J.parent < 0) {
            qmul(root_q, &local_q_[j * 4], q);
            for (int k = 0; k < 3; ++k)
                p[k] = M.root[k * 4 + 0] * jt[0] + M.root[k * 4 + 1] * jt[1] + M.root[k * 4 + 2] * jt[2] + M.root[k * 4 + 3];
        } else {
            const size_t pj = size_t(J.parent);
            qmul(&gq[pj * 4], &local_q_[j * 4], q);
            float t[3];
            qrot(&gq[pj * 4], jt, t);
            for (int k = 0; k < 3; ++k) p[k] = gp[pj * 3 + k] + t[k];
        }
        qnorm(q);
        if (int(j) == pelvis_) for (int k = 0; k < 3; ++k) p[k] += pelvis_offset_[k];
        float r[9];
        q_to_mat(q, r);
        float* g = &global_m_[j * 12];
        for (int row = 0; row < 3; ++row) {
            g[row * 4 + 0] = r[row * 3 + 0];
            g[row * 4 + 1] = r[row * 3 + 1];
            g[row * 4 + 2] = r[row * 3 + 2];
            g[row * 4 + 3] = p[row];
        }
    }
}

bool CharacterAnimator::joint_world(int j, const float feet[3], float yaw, float out[3]) const {
    if (!model_ || j < 0 || size_t(j) >= model_->joints.size()) return false;
    const float* g = &global_m_[size_t(j) * 12];
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float k = scale_;
    out[0] = feet[0] + k * (c * g[3] + s * g[11]);
    out[1] = feet[1] + k * (g[7] - drop_);
    out[2] = feet[2] + k * (-s * g[3] + c * g[11]);
    return true;
}

void CharacterAnimator::skin(const float feet[3], float yaw, std::vector<float>& out) const {
    if (!model_) { out.clear(); return; }
    const CharacterModel& M = *model_;
    out.resize(M.joints.size() * 12);
    // World = T(feet, less the planted foot's drop) * Ry(yaw) * S(scale);
    // +Z goes to (sin yaw, 0, cos yaw). The drop is in the model's own
    // metres, so it is scaled with the rest.
    const float k = scale_;
    const float c = std::cos(yaw) * k, s = std::sin(yaw) * k;
    const float W[12] = {c, 0, s, feet[0], 0, k, 0, feet[1] - k * drop_, -s, 0, c, feet[2]};
    for (size_t j = 0; j < M.joints.size(); ++j) {
        const float* G = &global_m_[j * 12];
        const float* B = M.joints[j].inv_bind;
        float GB[12];
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 4; ++k)
                GB[r * 4 + k] = G[r * 4 + 0] * B[0 * 4 + k] + G[r * 4 + 1] * B[1 * 4 + k] +
                                G[r * 4 + 2] * B[2 * 4 + k] + (k == 3 ? G[r * 4 + 3] : 0.0f);
        float* o = &out[j * 12];
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 4; ++k)
                o[r * 4 + k] = W[r * 4 + 0] * GB[0 * 4 + k] + W[r * 4 + 1] * GB[1 * 4 + k] +
                               W[r * 4 + 2] * GB[2 * 4 + k] + (k == 3 ? W[r * 4 + 3] : 0.0f);
    }
}

}  // namespace engine

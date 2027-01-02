#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "engine/foliage/undergrowth.h"
#include "engine/render/near_field.h"   // NearField::kSrvVis
#include "engine/render/ocean_detail.h"
#include "engine/render/wakes.h"
#include "engine/render/scene_targets.h"
#include "engine/render/shader_compile.h"
#include "worldgen/assign/json_lite.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace engine {
namespace {

const char* kShader = "engine/render/shaders/undergrowth.hlsl";
const char* kPack = "assets/textures/packed/foliage.bin";
const float kPi = 3.14159265f;

// Where each level hands over to the next, metres. A plant's second level is
// its last; a bush has three, the third this many times further out than the
// second (UndergrowthLook::detail_m is the first hand-over).
const float kLod2Ratio = 2.8f, kLodBand = 0.16f;
const float kDieS = 0.30f;                       // a broken bush comes apart over this
const float kNearCast = 20.0f, kMidCast = 116.0f, kLightCast = 24.0f;

std::string hr_text(const char* what, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s failed: 0x%08lX", what, static_cast<unsigned long>(hr));
    return buf;
}

Microsoft::WRL::ComPtr<ID3D12Resource> buffer(ID3D12Device* dev, UINT64 bytes, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = type;
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> r;
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&r)))) return nullptr;
    return r;
}

// One command list, run and waited for.
bool once(ID3D12Device* dev, ID3D12CommandQueue* q, const std::function<void(ID3D12GraphicsCommandList*)>& fn) {
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> al;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cl;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&al))) ||
        FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, al.Get(), nullptr, IID_PPV_ARGS(&cl))) ||
        FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
        return false;
    fn(cl.Get());
    if (FAILED(cl->Close())) return false;
    ID3D12CommandList* ls[] = {cl.Get()};
    q->ExecuteCommandLists(1, ls);
    q->Signal(fence.Get(), 1);
    if (fence->GetCompletedValue() < 1) {
        HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        fence->SetEventOnCompletion(1, ev);
        WaitForSingleObject(ev, INFINITE);
        CloseHandle(ev);
    }
    return true;
}

void to_state(ID3D12GraphicsCommandList* c, ID3D12Resource* r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER rb = {};
    rb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    rb.Transition.pResource = r;
    rb.Transition.StateBefore = a;
    rb.Transition.StateAfter = b;
    rb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    c->ResourceBarrier(1, &rb);
}

void frustum_planes(const float m[16], float out[6][4]) {
    for (int k = 0; k < 4; ++k) {
        const float x = m[k * 4], y = m[k * 4 + 1], z = m[k * 4 + 2], w = m[k * 4 + 3];
        out[0][k] = w + x; out[1][k] = w - x;
        out[2][k] = w + y; out[3][k] = w - y;
        out[4][k] = z;     out[5][k] = w - z;
    }
    for (int p = 0; p < 6; ++p) {
        const float l = std::sqrt(out[p][0] * out[p][0] + out[p][1] * out[p][1] + out[p][2] * out[p][2]);
        if (l > 0.0f) for (int k = 0; k < 4; ++k) out[p][k] /= l;
    }
}

uint32_t roll(int i, int j, uint32_t seed, uint32_t n) {
    uint32_t h = uint32_t(i) * 0x8DA6B343u ^ uint32_t(j) * 0xD8163841u ^ seed ^ n * 0xCB1AB31Fu;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
float unit(uint32_t h) { return float(h >> 8) * (1.0f / 16777216.0f); }

uint64_t plant_id(int kind, int i, int j) {
    return (uint64_t(kind & 0xFFFF) << 48) | ((uint64_t(i + 8388608) & 0xFFFFFFull) << 24) | (uint64_t(j + 8388608) & 0xFFFFFFull);
}

// undergrowth.hlsl's PlantFrame.
struct Frame {
    float view_proj[16];
    float cam[3]; float time;
    float wind_v[4];
    float prev_wind_v[4];
    float wind_drift[2]; float prev_drift[2];
    float prev_time; float trample_m; float far_plane; float debug;
    float look[4];      // scatter, through, gloss, spare
    float sea[4];       // its level, significant height, heading
};
static_assert(sizeof(Frame) == 176, "PlantFrame in undergrowth.hlsl");

}  // namespace

Undergrowth::Undergrowth() {}
Undergrowth::~Undergrowth() { shutdown(); }

int Undergrowth::layer(const std::string& name) const {
    const auto it = layers_.find(name);
    return it == layers_.end() ? 0 : it->second;
}

bool Undergrowth::load_config(const char* path, std::string& error) {
    kinds_.clear();
    per_biome_.clear();
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (!root.has("undergrowth")) return true;
        static const std::map<std::string, Form> forms = {
            {"shrub", Form::Shrub}, {"fern", Form::Fern}, {"rosette", Form::Rosette}, {"leafy", Form::Leafy},
            {"cranesbill", Form::Cranesbill}, {"daisy", Form::Daisy}, {"poppy", Form::Poppy}, {"spire", Form::Spire},
            {"seed_grass", Form::SeedGrass}, {"heather", Form::Heather}, {"reed", Form::Reed},
            {"sea_grass", Form::SeaGrass}, {"wrack", Form::Wrack}, {"kelp", Form::Kelp}};
        // A closed set of keys, refused on a typo: a misspelt one would
        // otherwise be a setting that does nothing.
        static const char* known[] = {"name", "form", "cell", "height", "patch_m", "cover", "shade", "sea_m", "max_slope", "clear_m",
                                      "leaf", "flower", "width", "card", "cards", "stems", "flowers", "droop", "flex", "gloss",
                                      "dense", "tint", "health", "item", "yield", "burst", "sea_density", "beds_m", "beds_density", "_note"};
        for (const jsonlite::Value& e : root.at("undergrowth").array("kinds")) {
            if (!e.has("name")) {
                if (e.has("_note")) continue;
                throw std::runtime_error("an entry has neither a name nor a _note");
            }
            Kind k;
            k.name = e.string("name");
            for (const auto& kv : e.obj) {
                bool ok = false;
                for (const char* q : known) ok = ok || kv.first == q;
                if (!ok) throw std::runtime_error(k.name + ": unknown key " + kv.first);
            }
            const auto f = forms.find(e.string("form"));
            if (f == forms.end()) throw std::runtime_error(k.name + ": no form " + e.string("form"));
            k.form = f->second;
            auto num = [&](const char* n, float& v) { if (e.has(n)) v = float(e.number(n)); };
            auto whole = [&](const char* n, int& v) { if (e.has(n)) v = int(e.number(n)); };
            auto pair = [&](const char* n, float* v) {
                if (!e.has(n)) return;
                const jsonlite::Array& a = e.array(n);
                if (a.size() != 2) throw std::runtime_error(k.name + "." + n + " wants two numbers");
                v[0] = float(a[0].num); v[1] = float(a[1].num);
            };
            num("cell", k.cell); pair("height", k.height); num("patch_m", k.patch_m); num("cover", k.cover);
            num("shade", k.shade); pair("sea_m", k.sea_m); num("max_slope", k.max_slope); num("clear_m", k.clear_m);
            num("width", k.width); num("card", k.card); whole("cards", k.cards); whole("stems", k.stems);
            whole("flowers", k.flowers); num("droop", k.droop); num("flex", k.flex); num("gloss", k.gloss);
            num("sea_density", k.sea_density); num("beds_m", k.beds_m); num("beds_density", k.beds_density);
            num("dense", k.dense); num("health", k.health); whole("yield", k.yield);
            if (e.has("item")) k.item = e.string("item");
            if (e.has("burst")) k.burst = e.string("burst");
            if (e.has("flower")) k.flower = e.string("flower");
            if (e.has("leaf")) for (const jsonlite::Value& l : e.array("leaf")) k.leaf.push_back(l.str);
            if (e.has("tint")) {
                const jsonlite::Array& a = e.array("tint");
                if (a.size() != 2 || a[0].arr.size() != 3 || a[1].arr.size() != 3) throw std::runtime_error(k.name + ".tint wants two colours");
                for (int s = 0; s < 2; ++s) for (int c = 0; c < 3; ++c) k.tint[s][c] = float(a[size_t(s)].arr[size_t(c)].num);
            }
            if (k.cell < 0.5f || k.height[0] <= 0.0f || k.height[1] < k.height[0]) throw std::runtime_error(k.name + ": cell of 0.5 m or more, height [lo, hi]");
            if (!k.weed() && (k.sea_density > 0.0f || k.beds_m > 0.0f || k.beds_density > 0.0f))
                throw std::runtime_error(k.name + ": sea_density and beds are the weeds' (sea_grass, wrack, kelp)");
            if (k.weed() && (k.sea_m[1] >= 0.0f || k.sea_m[0] >= k.sea_m[1] || k.bush() ||
                             std::max(k.sea_density, k.beds_density) * k.cell * k.cell > 1.0f || k.beds_m > 40.0f))
                throw std::runtime_error(k.name + ": weed wants sea_m [deepest, shallowest] under the sea, no health, at most one to a cell, beds_m of 40 or less");
            for (const Kind& o : kinds_) if (o.name == k.name) throw std::runtime_error(k.name + " is listed twice");
            kinds_.push_back(k);
        }
        most_.assign(kinds_.size(), 0.0f);
        for (const jsonlite::Value& b : root.array("biomes")) {
            std::vector<float> d(kinds_.size(), 0.0f);
            if (b.has("undergrowth"))
                for (const auto& kv : b.at("undergrowth").obj) {
                    size_t k = 0;
                    while (k < kinds_.size() && kinds_[k].name != kv.first) ++k;
                    if (k == kinds_.size()) throw std::runtime_error("a biome grows " + kv.first + ", which undergrowth.kinds does not list");
                    if (kinds_[k].weed()) throw std::runtime_error("a biome grows " + kv.first + ", which grows by depth (sea_density)");
                    d[k] = float(kv.second.num);
                    if (d[k] * kinds_[k].cell * kinds_[k].cell > 1.0f)
                        throw std::runtime_error(kv.first + ": more than one to a cell; give it a smaller `cell`");
                    most_[k] = std::max(most_[k], d[k]);
                }
            per_biome_.push_back(d);
        }
        load_sea_species(path, sea_);
        weed_floor_ = 0.0f; weed_top_ = -1.0e9f;
        for (size_t k = 0; k < kinds_.size(); ++k)
            if (kinds_[k].weed()) {
                most_[k] = std::max(kinds_[k].sea_density, kinds_[k].beds_density);
                weed_floor_ = std::min(weed_floor_, kinds_[k].sea_m[0]);
                weed_top_ = std::max(weed_top_, kinds_[k].sea_m[1]);
            }
    } catch (const std::exception& e) {
        error = std::string("archetypes.json undergrowth: ") + e.what();
        return false;
    }
    return true;
}

// The baked cards (tools/textures/build_foliage.py), or in their absence one
// plain leaf on every layer.
bool Undergrowth::load_cards(ID3D12Device* device, ID3D12CommandQueue* queue, D3D12_CPU_DESCRIPTOR_HANDLE at, std::string& error) {
    UINT size = 0, mips = 0, n = 0;
    std::vector<uint8_t> data;
    size_t body = 0;
    packed_ = false;
    if (FILE* f = std::fopen(kPack, "rb")) {
        std::fseek(f, 0, SEEK_END);
        const long bytes = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        data.resize(bytes > 0 ? size_t(bytes) : 0);
        const bool got = !data.empty() && std::fread(data.data(), 1, data.size(), f) == data.size();
        std::fclose(f);
        if (got && data.size() > 16 && std::memcmp(data.data(), "FOL1", 4) == 0) {
            std::memcpy(&size, &data[4], 4); std::memcpy(&mips, &data[8], 4); std::memcpy(&n, &data[12], 4);
            size_t each = 0;
            if (size >= 1 && size <= 4096 && mips >= 1 && mips <= 13 && n >= 1 && n <= 256) {
                for (UINT m = 0; m < mips; ++m) { const size_t w = std::max(size >> m, 1u); each += w * w * 4; }
                body = 16 + size_t(n) * 40;
                packed_ = data.size() == body + 2 * each * n;
            }
        }
        if (packed_)
            for (UINT l = 0; l < n; ++l) {
                char name[25] = {};
                std::memcpy(name, &data[16 + size_t(l) * 40], 24);
                layers_[name] = int(l);
            }
    }
    if (packed_) {
        for (const Kind& k : kinds_) {
            for (const std::string& c : k.leaf) if (!layers_.count(c)) { error = "undergrowth: " + k.name + " wants the card " + c + ", which foliage.bin has not got (run tools/textures/build_foliage.py)"; return false; }
            if (!k.flower.empty() && !layers_.count(k.flower)) { error = "undergrowth: " + k.name + " wants the card " + k.flower; return false; }
        }
    } else {
        layers_.clear();
        size = 64; mips = 7; n = 1;
        body = 0;
        data.clear();
        for (int t = 0; t < 2; ++t)
            for (UINT m = 0; m < mips; ++m) {
                const UINT w = size >> m;
                for (UINT y = 0; y < w; ++y)
                    for (UINT x = 0; x < w; ++x) {
                        const float u = (float(x) + 0.5f) / float(w) * 2 - 1, v = (float(y) + 0.5f) / float(w);
                        const float half = 0.75f * std::sin(kPi * std::min(1.0f, std::max(0.0f, v * 0.95f + 0.03f)));
                        const bool in = std::fabs(u) < half;
                        const uint8_t a[4] = {78, 112, 46, uint8_t(in ? 255 : 0)};
                        const uint8_t b[4] = {uint8_t(128 + 60 * u), 128, 150, uint8_t(std::fabs(u) < 0.06f ? 90 : 230)};
                        data.insert(data.end(), t ? b : a, (t ? b : a) + 4);
                    }
            }
    }
    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = td.Height = size;
    td.DepthOrArraySize = UINT16(n);
    td.MipLevels = UINT16(mips);
    td.SampleDesc.Count = 1;
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    const UINT subs = mips * n;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(subs);
    UINT64 total = 0;
    ComPtr<ID3D12Resource> up[2];
    size_t off = body;
    const DXGI_FORMAT fmt[2] = {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM};
    for (int t = 0; t < 2; ++t) {
        td.Format = fmt[t];
        const HRESULT hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex_[t]));
        if (FAILED(hr)) { error = hr_text("undergrowth cards", hr); return false; }
        device->GetCopyableFootprints(&td, 0, subs, 0, fp.data(), nullptr, nullptr, &total);
        up[t] = buffer(device, total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!up[t]) { error = "undergrowth card staging"; return false; }
        uint8_t* p = nullptr;
        up[t]->Map(0, nullptr, reinterpret_cast<void**>(&p));
        for (UINT l = 0; l < n; ++l)
            for (UINT m = 0; m < mips; ++m) {
                const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& q = fp[m + l * mips];
                const size_t w = std::max(size >> m, 1u);
                for (size_t y = 0; y < w; ++y, off += w * 4) std::memcpy(p + q.Offset + y * q.Footprint.RowPitch, &data[off], w * 4);
            }
        up[t]->Unmap(0, nullptr);
    }
    const bool ok = once(device, queue, [&](ID3D12GraphicsCommandList* c) {
        for (int t = 0; t < 2; ++t) {
            for (UINT s = 0; s < subs; ++s) {
                D3D12_TEXTURE_COPY_LOCATION d = {}, sl = {};
                d.pResource = tex_[t].Get();
                d.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                d.SubresourceIndex = s;
                sl.pResource = up[t].Get();
                sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                sl.PlacedFootprint = fp[s];
                c->CopyTextureRegion(&d, 0, 0, 0, &sl, nullptr);
            }
            to_state(c, tex_[t].Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
    });
    if (!ok) { error = "undergrowth card upload"; return false; }
    const UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (int t = 0; t < 2; ++t) {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = fmt[t];
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2DArray.MipLevels = mips;
        sd.Texture2DArray.ArraySize = n;
        D3D12_CPU_DESCRIPTOR_HANDLE h = at;
        h.ptr += SIZE_T(t) * inc;
        device->CreateShaderResourceView(tex_[t].Get(), &sd, h);
    }
    return true;
}

bool Undergrowth::pipelines(ID3D12Device* device, UINT srv, UINT trample_srv, UINT wake_fine_srv, std::string& error) {
    // The tables every lit pipeline declares over the shared heap
    // (FoliageRenderer::init), then this layer's cards and the trample map.
    const struct { UINT reg, n, at; } want[13] = {
        {8, 1, 0}, {20, 5, 24}, {25, 1, 38}, {26, 3, 40}, {29, 1, 45}, {38, 5, 48}, {43, 1, 65}, {30, 1, NearField::kSrvVis},
        {1, 2, srv}, {4, 1, trample_srv},
        // What the waves focus on a weed (caustics.hlsli), as the floor it stands on reads it.
        {32, 1, OceanDetail::kSrvSlot}, {33, 1, Wakes::kSrvSlot}, {34, 1, wake_fine_srv}};
    D3D12_DESCRIPTOR_RANGE r[13] = {};
    for (int k = 0; k < 13; ++k) {
        r[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        r[k].BaseShaderRegister = want[k].reg;
        r[k].NumDescriptors = want[k].n;
        r[k].OffsetInDescriptorsFromTableStart = want[k].at;
    }
    D3D12_ROOT_PARAMETER p[5] = {};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
    p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[1].Descriptor.ShaderRegister = 2;
    p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[2].Descriptor.ShaderRegister = 0;
    p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p[3].DescriptorTable.NumDescriptorRanges = 13;
    p[3].DescriptorTable.pDescriptorRanges = r;
    p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p[4].Constants.ShaderRegister = 3;
    p[4].Constants.Num32BitValues = 17;   // a shadow pass's view-projection; the pass
    for (D3D12_ROOT_PARAMETER& q : p) q.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_STATIC_SAMPLER_DESC s[5] = {};
    for (D3D12_STATIC_SAMPLER_DESC& q : s) {
        q.MaxLOD = D3D12_FLOAT32_MAX;
        q.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        q.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
        q.MaxAnisotropy = 1;
    }
    s[0].ShaderRegister = 0;                                  // the cards
    s[0].Filter = D3D12_FILTER_ANISOTROPIC; s[0].MaxAnisotropy = 4;
    s[0].AddressU = s[0].AddressV = s[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    s[1].ShaderRegister = 1;                                  // as FoliageRenderer's s1, s3 and s4
    s[1].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT; s[1].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    s[1].AddressU = s[1].AddressV = s[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    s[2].ShaderRegister = 3;
    s[2].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    s[2].AddressU = s[2].AddressV = s[2].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    s[3].ShaderRegister = 4;
    s[3].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
    s[3].AddressU = s[3].AddressV = s[3].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    s[4].ShaderRegister = 2;                                  // the trample map: a torus
    s[4].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    s[4].AddressU = s[4].AddressV = s[4].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    D3D12_ROOT_SIGNATURE_DESC rd = {};
    rd.NumParameters = 5;
    rd.pParameters = p;
    rd.NumStaticSamplers = 5;
    rd.pStaticSamplers = s;
    rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    ComPtr<ID3DBlob> sig, err;
    HRESULT hr = D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
    if (FAILED(hr)) { error = std::string("undergrowth root: ") + (err ? static_cast<const char*>(err->GetBufferPointer()) : ""); return false; }
    hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root_));
    if (FAILED(hr)) { error = hr_text("undergrowth root", hr); return false; }

    const D3D12_INPUT_ELEMENT_DESC in[5] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
    auto make = [&](const char* vs_e, const char* ps_e, D3D12_COMPARISON_FUNC func, bool write, bool colour, ComPtr<ID3D12PipelineState>& out) {
        ComPtr<ID3DBlob> vs, ps;
        if (!compile_shader(kShader, vs_e, "vs_5_1", vs, error) || !compile_shader(kShader, ps_e, "ps_5_1", ps, error)) return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = root_.Get();
        pd.InputLayout = {in, 5};
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
            pd.BlendState.RenderTarget[i].RenderTargetWriteMask = colour ? D3D12_COLOR_WRITE_ENABLE_ALL : 0;
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = write ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        pd.DepthStencilState.DepthFunc = func;
        pd.SampleMask = UINT_MAX;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        if (colour || &out == &depth_pso_) scene_targets::declare(pd, colour);
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        const HRESULT h = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&out));
        if (FAILED(h)) { error = hr_text("undergrowth pipeline", h); return false; }
        return true;
    };
    // Coverage decided once, depth only, then each pixel shaded once over it:
    // the trees' and the grass's scheme.
    return make("vs_plant", "ps_plant_depth", D3D12_COMPARISON_FUNC_LESS, true, false, depth_pso_) &&
           make("vs_plant", "ps_plant", D3D12_COMPARISON_FUNC_EQUAL, false, true, colour_pso_) &&
           make("vs_plant_shadow", "ps_plant_shadow", D3D12_COMPARISON_FUNC_LESS, true, false, shadow_pso_);
}

bool Undergrowth::init(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12DescriptorHeap* heap, UINT srv, UINT trample_srv, UINT wake_fine_srv,
                       const char* archetypes_path, std::string& error) {
    if (!load_config(archetypes_path, error)) return false;
    D3D12_CPU_DESCRIPTOR_HANDLE at = heap->GetCPUDescriptorHandleForHeapStart();
    at.ptr += SIZE_T(srv) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (!load_cards(device, queue, at, error)) return false;
    if (kinds_.empty()) return true;
    if (!pipelines(device, srv, trample_srv, wake_fine_srv, error)) return false;

    Mesh all;
    models_.assign(kinds_.size() * kVariants * 3, Model{});
    crowns_.assign(kinds_.size() * kVariants, Crown{});
    for (size_t k = 0; k < kinds_.size(); ++k)
        for (int v = 0; v < kVariants; ++v) {
            const int levels = kinds_[k].bush() ? 3 : 2;
            for (int l = 0; l < levels; ++l) {
                Mesh m;
                Crown c;
                build_model(int(k), v, l, m, c);
                if (l == 0) crowns_[k * kVariants + size_t(v)] = c;
                Model& o = models_[(k * kVariants + size_t(v)) * 3 + size_t(l)];
                o.first = uint32_t(all.i.size());
                o.count = uint32_t(m.i.size());
                const uint32_t base = uint32_t(all.v.size());   // absolute indices (CLAUDE.md, BaseVertexLocation)
                all.v.insert(all.v.end(), m.v.begin(), m.v.end());
                for (uint32_t i : m.i) all.i.push_back(base + i);
            }
            if (levels == 2) models_[(k * kVariants + size_t(v)) * 3 + 2] = models_[(k * kVariants + size_t(v)) * 3 + 1];
        }
    const UINT64 vb = all.v.size() * sizeof(Vertex), ib = all.i.size() * 4;
    vb_ = buffer(device, vb, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
    ib_ = buffer(device, ib, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON);
    ComPtr<ID3D12Resource> up = buffer(device, vb + ib, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!vb_ || !ib_ || !up) { error = "undergrowth mesh buffers"; return false; }
    uint8_t* p = nullptr;
    up->Map(0, nullptr, reinterpret_cast<void**>(&p));
    std::memcpy(p, all.v.data(), size_t(vb));
    std::memcpy(p + vb, all.i.data(), size_t(ib));
    up->Unmap(0, nullptr);
    if (!once(device, queue, [&](ID3D12GraphicsCommandList* c) {
            c->CopyBufferRegion(vb_.Get(), 0, up.Get(), 0, vb);
            c->CopyBufferRegion(ib_.Get(), 0, up.Get(), vb, ib);
            to_state(c, vb_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
            to_state(c, ib_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_INDEX_BUFFER);
        })) { error = "undergrowth mesh upload"; return false; }
    vbv_ = {vb_->GetGPUVirtualAddress(), UINT(vb), sizeof(Vertex)};
    ibv_ = {ib_->GetGPUVirtualAddress(), UINT(ib), DXGI_FORMAT_R32_UINT};
    for (UINT f = 0; f < kFrames; ++f) {
        inst_[f] = buffer(device, UINT64(kMaxInst) * sizeof(UndergrowthGpu), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        cb_[f] = buffer(device, 256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        if (!inst_[f] || !cb_[f]) { error = "undergrowth frame buffers"; return false; }
        inst_[f]->Map(0, nullptr, reinterpret_cast<void**>(&inst_cpu_[f]));
        cb_[f]->Map(0, nullptr, &cb_cpu_[f]);
    }
    char b[200];
    std::snprintf(b, sizeof b, "undergrowth: %zu kinds, %zu vertices, %zu triangles of models%s", kinds_.size(), all.v.size(), all.i.size() / 3,
                  packed_ ? "" : "; NO CARDS -- run: python -I tools/textures/build_foliage.py");
    note_ = b;
    ready_ = true;
    return true;
}

// --- where they grow ----------------------------------------------------------

void Undergrowth::shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stop_ = true;
    }
    cv_.notify_all();
    for (std::thread& t : threads_) t.join();
    threads_.clear();
}

void Undergrowth::set_world(const worldgen::SeedWorld* w, const worldgen::WorldParams* wp, const worldgen::ArchetypeTable* table) {
    shutdown();
    world_ = w; wp_ = wp; table_ = table;
    tiles_.clear(); queue_.clear(); done_.clear(); in_flight_.clear();
    forget();
    last_cx_ = last_cz_ = 1 << 30;
    stop_ = false;
    if (ready_ && world_ && table_)
        for (int t = 0; t < 2; ++t) threads_.push_back(std::thread(&Undergrowth::worker, this));
}

void Undergrowth::worker() {
    for (;;) {
        Key k;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            k = queue_.front();
            queue_.pop_front();
            in_flight_.insert(k);
        }
        std::vector<Inst> out;
        place(k, out);
        std::lock_guard<std::mutex> lk(mu_);
        in_flight_.erase(k);
        done_.push_back(std::make_pair(k, std::move(out)));
    }
}

void Undergrowth::place(Key key, std::vector<Inst>& out) const {
    const worldgen::SeedWorld& w = *world_;
    const worldgen::WorldParams& wp = *wp_;
    const worldgen::ArchetypeTable& table = *table_;
    const float x0 = float(key.x) * kTileM, z0 = float(key.z) * kTileM, x1 = x0 + kTileM, z1 = z0 + kTileM;
    auto ground = [&](float x, float z) { return worldgen::terrain_height(w, wp, table, x, z, std::sqrt(x * x + z * z) / wp.radius); };
    bool land = false, sea = false;
    {
        const float mx = 0.5f * (x0 + x1), mz = 0.5f * (z0 + z1);
        if (mx * mx + mz * mz > wp.radius * wp.radius) return;
        int bio[4]; float bw[4];
        const int n = worldgen::biome_mix(w, wp, mx, mz, bio, bw);
        bool any = false;
        for (int b = 0; b < n; ++b)
            if (bio[b] >= 0 && size_t(bio[b]) < per_biome_.size())
                for (float d : per_biome_[size_t(bio[b])]) any = any || d > 0.0f;
        // A tile is a sixteenth of the narrowest blend: nothing at its middle
        // means nothing worth having at its corner. (Open sea, mostly.)
        land = any;
        // Weed, where the floor under any of nine points is at a depth some of it keeps to.
        for (int q = 0; q < 9 && weed_top_ > -1.0e8f && !sea; ++q) {
            const float up = ground(x0 + 0.5f * kTileM * float(q % 3), z0 + 0.5f * kTileM * float(q / 3)) - table.sea_level;
            sea = up > weed_floor_ - 4.0f && up < weed_top_ + 4.0f;
        }
        if (!land && !sea) return;
    }
    // What a plant keeps clear of: trunks, rocks, and the plants there are to
    // pick, which must not be lost under one there is not.
    struct Disc { float x, z, r; };
    std::vector<Disc> trunks, clear;
    const float reach = 6.0f;
    if (land) {
        const float c = table.trees.cell;
        std::vector<worldgen::TreeInstance> t;
        worldgen::trees_in_cells(w, wp, table, int(std::floor((x0 - reach) / c)), int(std::floor((z0 - reach) / c)),
                                 int(std::ceil((x1 + reach) / c)), int(std::ceil((z1 + reach) / c)), t);
        for (const worldgen::TreeInstance& q : t) trunks.push_back({q.x, q.z, 0.0f});
    }
    if (table.rocks.present)
        for (size_t k = 0; k < table.rocks.kinds.size(); ++k) {
            const worldgen::RockKind& rk = table.rocks.kinds[k];
            const float m = 0.5f * rk.size_max + 1.0f;
            std::vector<worldgen::RockInstance> r;
            worldgen::rocks_in_cells(w, wp, table, int(k), int(std::floor((x0 - m) / rk.cell)), int(std::floor((z0 - m) / rk.cell)),
                                     int(std::ceil((x1 + m) / rk.cell)), int(std::ceil((z1 + m) / rk.cell)), r);
            for (const worldgen::RockInstance& q : r) clear.push_back({q.x, q.z, 0.45f * q.size});
        }
    if (table.forage.present)
        for (size_t s = 0; s < table.forage.species.size(); ++s) {
            const float c = table.forage.species[s].cell;
            std::vector<worldgen::ForageInstance> f;
            worldgen::forage_in_cells(w, wp, table, int(s), int(std::floor((x0 - 2) / c)), int(std::floor((z0 - 2) / c)),
                                      int(std::ceil((x1 + 2) / c)), int(std::ceil((z1 + 2) / c)), f);
            for (const worldgen::ForageInstance& q : f) clear.push_back({q.x, q.z, 0.35f});
        }

    // The beds on the sea floor: what is in one kept clear, its middle for the
    // weed that stands round it.
    std::vector<Disc> beds;
    if (sea)
        for (size_t s = 0; s < sea_.size(); ++s) {
            const float c = sea_[s].cell, m = 41.0f;
            for (int j = int(std::floor((z0 - m) / c)); j <= int(std::floor((z1 + m) / c)); ++j)
                for (int i = int(std::floor((x0 - m) / c)); i <= int(std::floor((x1 + m) / c)); ++i) {
                    Disc b = {0, 0, sea_[s].patch_radius};
                    if (!sea_bed_at(w, wp, table, sea_[s], int(s), i, j, b.x, b.z)) continue;
                    beds.push_back(b);
                    std::vector<worldgen::ForageInstance> f;
                    sea_bed_plants(w, wp, table, sea_[s], int(s), 0, i, j, f);
                    for (const worldgen::ForageInstance& q : f) clear.push_back({q.x, q.z, 0.55f});
                }
        }

    const uint32_t seed = w.s_tree_patch ^ 0x51ED270Bu;     // presentation: derived, not a worldgen feature id
    std::vector<Disc> bushes;                                // this tile's, which the smaller plants grow round
    for (size_t kk = 0; kk < kinds_.size(); ++kk) {
        const Kind& K = kinds_[kk];
        if (most_[kk] <= 0.0f || !(K.weed() ? sea : land)) continue;
        const uint32_t sk = seed ^ (uint32_t(kk + 1) * 0x9E3779B1u);
        const float c = K.cell, top = most_[kk] * c * c * (1.0f + std::fabs(K.shade));
        const int i0 = int(std::ceil(x0 / c)), i1 = int(std::ceil(x1 / c)), j0 = int(std::ceil(z0 / c)), j1 = int(std::ceil(z1 / c));
        for (int j = j0; j < j1; ++j)
            for (int i = i0; i < i1; ++i) {
                const float keep = unit(roll(i, j, sk, 0));
                if (keep >= top) continue;                    // cheap: no biome could keep it
                const float x = (float(i) + 0.08f + 0.84f * unit(roll(i, j, sk, 1))) * c;
                const float z = (float(j) + 0.08f + 0.84f * unit(roll(i, j, sk, 2))) * c;
                float chance = K.patch_m > 0.0f ? tree_patch(x, z, 1.0f / K.patch_m, K.cover, 0.10f, sk) : 1.0f;
                if (K.weed()) {
                    chance *= K.sea_density;
                    for (const Disc& b : beds) {
                        const float q = std::sqrt((b.x - x) * (b.x - x) + (b.z - z) * (b.z - z));
                        // A ring: thick just outside the bed, thinning to its reach, and a few inside.
                        if (q < K.beds_m) chance = std::max(chance, K.beds_density * (q < b.r ? 0.25f : 1.0f - (q - b.r) / (K.beds_m - b.r)));
                    }
                    chance *= c * c;
                    if (keep >= chance) continue;
                    const float h0 = ground(x, z) - table.sea_level;
                    // It thins towards both ends of its depths: none of it ends on a contour.
                    const float band = 0.22f * (K.sea_m[1] - K.sea_m[0]);
                    chance *= std::max(0.0f, std::min(1.0f, std::min(h0 - K.sea_m[0], K.sea_m[1] - h0) / band));
                }
                if (!K.weed() && keep >= top * chance) continue;
                int bio[4]; float bw[4];
                if (!K.weed()) {
                    const int n = worldgen::biome_mix(w, wp, x, z, bio, bw);
                    float d = 0.0f;
                    for (int b = 0; b < n; ++b)
                        if (bio[b] >= 0 && size_t(bio[b]) < per_biome_.size()) d += bw[b] * per_biome_[size_t(bio[b])][kk];
                    chance *= d * c * c;
                }
                if (K.shade != 0.0f) {
                    float near_t = 0.0f;
                    for (const Disc& t : trunks) {
                        const float q = (t.x - x) * (t.x - x) + (t.z - z) * (t.z - z);
                        if (q < reach * reach) near_t += 1.0f - std::sqrt(q) / reach;
                    }
                    const float under = std::min(1.0f, near_t * 0.8f);
                    chance *= K.shade > 0 ? 1.0f - K.shade + 2.0f * K.shade * under : 1.0f + K.shade * (2.0f * under - 1.0f);
                }
                if (keep >= chance) continue;
                const float size01 = unit(roll(i, j, sk, 3));
                const float h = K.height[0] + (K.height[1] - K.height[0]) * size01;
                const float foot = K.bush() ? 0.28f * h * K.width : 0.10f;
                bool ok = true;
                for (const Disc& t : trunks) ok = ok && (t.x - x) * (t.x - x) + (t.z - z) * (t.z - z) > (0.75f + foot) * (0.75f + foot);
                for (const Disc& r : clear) ok = ok && (r.x - x) * (r.x - x) + (r.z - z) * (r.z - z) > (r.r + foot) * (r.r + foot);
                for (const Disc& b : bushes) ok = ok && (b.x - x) * (b.x - x) + (b.z - z) * (b.z - z) > (b.r + foot) * (b.r + foot);
                if (!ok) continue;
                if (worldgen::ground_claimed(w, table, x, z, K.bush() ? 2.0f + foot : 0.5f)) continue;
                const float rr = std::sqrt(x * x + z * z) / wp.radius;
                float y = worldgen::terrain_height(w, wp, table, x, z, rr);
                const float up = y - table.sea_level;
                if (up < K.sea_m[0] || up > K.sea_m[1]) continue;
                if (K.weed() && up + 1.15f * h > -0.3f) continue;     // under the water, tips and all
                const float hx = worldgen::terrain_height(w, wp, table, x + 0.6f, z, rr) - worldgen::terrain_height(w, wp, table, x - 0.6f, z, rr);
                const float hz = worldgen::terrain_height(w, wp, table, x, z + 0.6f, rr) - worldgen::terrain_height(w, wp, table, x, z - 0.6f, rr);
                const float slope = std::sqrt(hx * hx + hz * hz) / 1.2f;
                if (keep >= chance * std::max(0.0f, 1.0f - (slope / K.max_slope) * (slope / K.max_slope))) continue;
                // The real surface, where layer 6 has moved it: stepped down from
                // the first open air, then halved. Under a roof nothing grows.
                auto rock = [&](float q) { return worldgen::terrain_density(w, wp, table, x, q, z) > 0.0f; };
                if (rock(y + 0.08f) || !rock(y - 0.08f)) {
                    float a = y + 7.0f;
                    if (rock(a)) continue;
                    float b = a;
                    bool hit = false;
                    for (int s = 0; s < 18 && !hit; ++s) { a = b; b -= 0.8f; hit = rock(b); }
                    if (!hit) continue;
                    for (int s = 0; s < 6; ++s) { const float m = 0.5f * (a + b); (rock(m) ? b : a) = m; }
                    y = b;
                }
                if (rock(y + 1.8f)) continue;
                // Layer 6 may have moved the floor metres off the height asked above.
                if (K.weed() && (y - table.sea_level < K.sea_m[0] || y - table.sea_level > K.sea_m[1] || y - table.sea_level + 1.15f * h > -0.3f)) continue;
                Inst q = {};
                q.x = x; q.y = y; q.z = z;
                q.yaw = unit(roll(i, j, sk, 4)) * 2.0f * kPi;
                q.scale = h / nominal(int(kk));
                // Half the ground's lean: plants grow up, not out of a slope.
                q.nx = -0.5f * std::max(-0.8f, std::min(0.8f, hx / 1.2f));
                q.nz = -0.5f * std::max(-0.8f, std::min(0.8f, hz / 1.2f));
                q.r0 = unit(roll(i, j, sk, 5));
                q.r1 = unit(roll(i, j, sk, 6));
                q.id = plant_id(int(kk), i, j);
                q.kind = uint16_t(kk);
                q.variant = uint8_t(roll(i, j, sk, 7) % kVariants);
                out.push_back(q);
                if (K.bush()) bushes.push_back({x, z, 0.36f * h * K.width});
            }
    }
}

bool Undergrowth::update(float x, float z, float range, bool settle, const BoxFn& on_new) {
    if (threads_.empty()) return false;
    const float radius = range * 0.87f + 8.0f;
    bool changed = false;
    for (int pass = 0; pass < 6000; ++pass) {
        std::vector<std::pair<Key, std::vector<Inst> > > got;
        {
            std::lock_guard<std::mutex> lk(mu_);
            got.swap(done_);
        }
        for (auto& d : got) {
            for (Inst& i : d.second) i.hidden = blocked_ && blocked_(i.x, i.y, i.z);
            if (on_new && !d.second.empty()) {
                float lo = 1e30f, hi = -1e30f;
                // Only what keeps the grass off its foot: a tile of weed has none to re-bake.
                for (const Inst& i : d.second) if (kinds_[i.kind].clear_m > 0.0f) { lo = std::min(lo, i.y); hi = std::max(hi, i.y); }
                const float a[3] = {d.first.x * kTileM, lo - 1, d.first.z * kTileM};
                const float b[3] = {a[0] + kTileM - 0.01f, hi + 1, a[2] + kTileM - 0.01f};
                if (hi >= lo) on_new(a, b);
            }
            // Bushes first: they are seen twice as far as what stands between
            // them, so a far tile's walk stops at the first small plant.
            std::stable_partition(d.second.begin(), d.second.end(), [&](const Inst& i) { return kinds_[i.kind].far_seen(); });
            tiles_[d.first] = std::move(d.second);
            changed = true;
        }
        const int cx = int(std::floor(x / kTileM)), cz = int(std::floor(z / kTileM));
        if (cx != last_cx_ || cz != last_cz_ || range != last_range_) {
            last_cx_ = cx; last_cz_ = cz; last_range_ = range;
            const int n = int(std::ceil(radius / kTileM)) + 1;
            std::vector<std::pair<float, Key> > want;
            auto far_of = [&](const Key& k) {
                const float dx = (float(k.x) + 0.5f) * kTileM - x, dz = (float(k.z) + 0.5f) * kTileM - z;
                return std::sqrt(dx * dx + dz * dz) - 0.7072f * kTileM;
            };
            for (int j = cz - n; j <= cz + n; ++j)
                for (int i = cx - n; i <= cx + n; ++i) {
                    const Key k = {i, j};
                    const float d = far_of(k);
                    // Half a tile past the reach: the player crosses into the
                    // next tile before this list is made again.
                    if (d <= radius + 0.5f * kTileM && !tiles_.count(k)) want.push_back(std::make_pair(d, k));
                }
            std::sort(want.begin(), want.end(), [](const std::pair<float, Key>& a, const std::pair<float, Key>& b) { return a.first < b.first; });
            {
                std::lock_guard<std::mutex> lk(mu_);
                queue_.clear();
                for (const auto& q : want) if (!in_flight_.count(q.second)) queue_.push_back(q.second);
            }
            cv_.notify_all();
            for (auto it = tiles_.begin(); it != tiles_.end();)
                it = far_of(it->first) > radius + 1.6f * kTileM ? tiles_.erase(it) : std::next(it);
        }
        bool settled;
        {
            std::lock_guard<std::mutex> lk(mu_);
            settled = queue_.empty() && in_flight_.empty() && done_.empty();
        }
        if (!settle || settled) break;
        Sleep(1);
    }
    return changed;
}

void Undergrowth::invalidate_box(const float lo[3], const float hi[3]) {
    if (!blocked_) return;
    for (auto& t : tiles_) {
        const float x0 = t.first.x * kTileM, z0 = t.first.z * kTileM;
        if (x0 > hi[0] + 1 || x0 + kTileM < lo[0] - 1 || z0 > hi[2] + 1 || z0 + kTileM < lo[2] - 1) continue;
        for (Inst& i : t.second)
            if (i.x >= lo[0] - 1 && i.x <= hi[0] + 1 && i.z >= lo[2] - 1 && i.z <= hi[2] + 1) i.hidden = blocked_(i.x, i.y, i.z);
    }
}
void Undergrowth::invalidate_all() {
    const float lo[3] = {-1e9f, -1e9f, -1e9f}, hi[3] = {1e9f, 1e9f, 1e9f};
    invalidate_box(lo, hi);
}

void Undergrowth::clear_tops(int sx0, int sz0, float* tops) const {
    const float x0 = float(sx0) * 0.5f, z0 = float(sz0) * 0.5f, m = 1.2f;
    for (int tz = int(std::floor((z0 - m) / kTileM)); tz <= int(std::floor((z0 + 16 + m) / kTileM)); ++tz)
        for (int tx = int(std::floor((x0 - m) / kTileM)); tx <= int(std::floor((x0 + 16 + m) / kTileM)); ++tx) {
            const auto t = tiles_.find(Key{tx, tz});
            if (t == tiles_.end()) continue;
            for (const Inst& f : t->second) {
                const float r = kinds_[f.kind].clear_m * f.scale;
                if (r <= 0.0f || f.hidden || broken_.count(f.id)) continue;
                for (int hz = std::max(0, int(std::floor((f.z - r - z0) * 2))); hz <= std::min(31, int(std::floor((f.z + r - z0) * 2))); ++hz)
                    for (int hx = std::max(0, int(std::floor((f.x - r - x0) * 2))); hx <= std::min(31, int(std::floor((f.x + r - x0) * 2))); ++hx) {
                        const float dx = x0 + (float(hx) + 0.5f) * 0.5f - f.x, dz = z0 + (float(hz) + 0.5f) * 0.5f - f.z;
                        if (dx * dx + dz * dz <= r * r) tops[hz * 32 + hx] = 1.0e30f;
                    }
            }
        }
}

size_t Undergrowth::resident() const {
    size_t n = 0;
    for (const auto& t : tiles_) n += t.second.size();
    return n;
}
float Undergrowth::height_of(const Inst& i) const { return nominal(i.kind) * i.scale; }
float Undergrowth::radius_of(const Inst& i) const { return crowns_[size_t(i.kind) * kVariants + i.variant].rad * i.scale; }

bool Undergrowth::nearest(const float p[3], int kind, Inst& out) const {
    float best = 1e30f;
    for (const auto& t : tiles_)
        for (const Inst& i : t.second) {
            if (i.hidden || broken_.count(i.id) || (kind >= 0 ? int(i.kind) != kind : !kinds_[i.kind].bush())) continue;
            const float d = (i.x - p[0]) * (i.x - p[0]) + (i.z - p[2]) * (i.z - p[2]);
            if (d < best) { best = d; out = i; }
        }
    return best < 1e29f;
}

// --- breaking one ---------------------------------------------------------------

void Undergrowth::strike_shapes(const float p[3], float radius, std::vector<Shape>& out) const {
    const int cx = int(std::floor(p[0] / kTileM)), cz = int(std::floor(p[2] / kTileM));
    for (int j = cz - 1; j <= cz + 1; ++j)
        for (int i = cx - 1; i <= cx + 1; ++i) {
            const auto t = tiles_.find(Key{i, j});
            if (t == tiles_.end()) continue;
            for (const Inst& q : t->second) {
                if (!kinds_[q.kind].bush() || q.hidden || broken_.count(q.id)) continue;
                const float r = radius_of(q), h = height_of(q), dx = q.x - p[0], dz = q.z - p[2];
                if (dx * dx + dz * dz > (radius + r) * (radius + r)) continue;
                Shape s;
                s.id = q.id;
                s.kind = q.kind;
                // Its crown a little inside what is seen: a swing that only
                // brushes the leaf tips goes by.
                s.r = std::min(0.80f * r, 0.45f * h);
                s.a[0] = s.b[0] = q.x; s.a[2] = s.b[2] = q.z;
                s.a[1] = q.y + s.r;
                s.b[1] = q.y + std::max(s.r, h - s.r);
                out.push_back(s);
            }
        }
}

Undergrowth::Blow Undergrowth::strike(uint64_t id, float damage, float push_x, float push_z) {
    Blow r;
    if (broken_.count(id) || damage <= 0.0f) return r;
    for (const auto& t : tiles_)
        for (const Inst& q : t.second) {
            if (q.id != id || q.hidden || !kinds_[q.kind].bush()) continue;
            const Kind& K = kinds_[q.kind];
            const Crown& c = crowns_[size_t(q.kind) * kVariants + q.variant];
            r.hit = true;
            r.kind = q.kind;
            r.foot[0] = q.x; r.foot[1] = q.y; r.foot[2] = q.z;
            r.mid[0] = q.x; r.mid[1] = q.y + c.mid * q.scale; r.mid[2] = q.z;
            r.radius = c.rad * q.scale;
            r.height = height_of(q);
            const float l = std::sqrt(push_x * push_x + push_z * push_z);
            shakes_[id] = {now_, l > 1e-4f ? push_x / l : 1.0f, l > 1e-4f ? push_z / l : 0.0f};
            float& took = hurt_[id];
            took += damage;
            if (took >= K.health) {
                hurt_.erase(id);
                broken_.insert(id);
                dying_.push_back({q, now_});
                r.gone = true;
                r.gives = K.yield;
            }
            return r;
        }
    return r;
}

bool Undergrowth::save(const char* path, uint64_t field_id, std::string& error) const {
    FILE* f = std::fopen(path, "wb");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    // By NAME: a kind's place in the table may change under a save.
    const uint32_t nk = uint32_t(kinds_.size()), n = uint32_t(broken_.size());
    std::fwrite("BSH1", 1, 4, f);
    std::fwrite(&field_id, 8, 1, f);
    std::fwrite(&nk, 4, 1, f);
    for (const Kind& k : kinds_) {
        char name[32] = {};
        std::snprintf(name, sizeof name, "%s", k.name.c_str());
        std::fwrite(name, 1, 32, f);
    }
    std::fwrite(&n, 4, 1, f);
    for (uint64_t id : broken_) std::fwrite(&id, 8, 1, f);
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    if (!ok) error = std::string("cannot write ") + path;
    return ok;
}

// No file is a world where nothing has been broken.
bool Undergrowth::load(const char* path, uint64_t field_id, std::string& error) {
    FILE* f = std::fopen(path, "rb");
    if (!f) { forget(); return true; }
    char magic[4] = {};
    uint64_t fid = 0;
    uint32_t nk = 0, n = 0;
    bool ok = std::fread(magic, 1, 4, f) == 4 && std::memcmp(magic, "BSH1", 4) == 0 && std::fread(&fid, 8, 1, f) == 1 &&
              std::fread(&nk, 4, 1, f) == 1 && nk < 4096;
    if (ok && fid != field_id) { error = std::string(path) + " is another world's"; std::fclose(f); return false; }
    std::vector<int> to;
    for (uint32_t k = 0; ok && k < nk; ++k) {
        char name[33] = {};
        ok = std::fread(name, 1, 32, f) == 32;
        int at = -1;
        for (size_t q = 0; q < kinds_.size(); ++q) if (kinds_[q].name == name) at = int(q);
        to.push_back(at);
    }
    std::unordered_set<uint64_t> got;
    ok = ok && std::fread(&n, 4, 1, f) == 1;
    for (uint32_t i = 0; ok && i < n; ++i) {
        uint64_t id = 0;
        ok = std::fread(&id, 8, 1, f) == 1;
        const size_t k = size_t(id >> 48);
        if (ok && k < to.size() && to[k] >= 0) got.insert((uint64_t(to[k]) << 48) | (id & 0xFFFFFFFFFFFFull));
    }
    std::fclose(f);
    if (!ok) { error = std::string(path) + " is not a bush save"; return false; }
    forget();
    broken_.swap(got);
    return true;
}

// --- drawing ----------------------------------------------------------------------

void Undergrowth::prepare(UINT frame, const UndergrowthFrameInputs& in) {
    const auto cpu0 = std::chrono::steady_clock::now();
    for (auto& l : lists_[frame]) l.clear();
    drawn_ = tris_ = 0;
    if (!ready_) return;
    was_ = in.prev_time;
    now_ = in.time;
    shadow_cb_[frame] = in.shadow_cb;
    heap_[frame] = in.heap;
    Frame fr = {};
    std::memcpy(fr.view_proj, in.view_proj, sizeof fr.view_proj);
    for (int k = 0; k < 3; ++k) fr.cam[k] = in.cam_pos[k];
    fr.time = in.time;
    std::memcpy(fr.wind_v, in.wind_v, 16);
    std::memcpy(fr.prev_wind_v, in.prev_wind_v, 16);
    std::memcpy(fr.wind_drift, in.wind_drift, 8);
    std::memcpy(fr.prev_drift, in.prev_wind_drift, 8);
    fr.prev_time = in.prev_time;
    fr.trample_m = in.trample_m;
    fr.far_plane = in.far_plane;
    fr.debug = look.debug;
    fr.look[0] = look.scatter; fr.look[1] = look.through; fr.look[2] = look.gloss;
    fr.sea[0] = in.sea_level; fr.sea[1] = in.sea_hs; fr.sea[2] = in.sea_dir[0]; fr.sea[3] = in.sea_dir[1];
    std::memcpy(cb_cpu_[frame], &fr, sizeof fr);

    float planes[6][4];
    frustum_planes(in.view_proj, planes);
    // The bushes reach nearly as far as the ground cover; the small plants
    // stop where they would be a few pixels.
    const float bush_far = in.range * 0.87f, plant_far = std::max(28.0f, std::min(72.0f, in.range * 0.40f));
    const float lod1 = std::max(1.0f, look.detail_m), lod2 = lod1 * kLod2Ratio;
    // The casters' own hand-overs move out with the picture's, or a bush would
    // be lit through one arrangement of leaves and drawn with another.
    const float cast1 = lod1 * 0.53f, cast2 = lod2 * 1.07f;
    const float near_cast = kNearCast + std::max(0.0f, in.shadow_near - 14.0f);

    struct Draw { const Inst* i; uint32_t model; float fade; };
    std::vector<Draw> list[4];
    const float bush1 = lod1;
    auto consider = [&](const Inst& q, float die) {
        const Kind& K = kinds_[q.kind];
        // Water hides what a strap is made of long before the air would.
        const float lod1 = K.weed() ? std::min(bush1, K.far_seen() ? 24.0f : 13.0f) : bush1;
        const float dx = q.x - in.cam_pos[0], dy = q.y - in.cam_pos[1], dz = q.z - in.cam_pos[2];
        const float flat = std::sqrt(dx * dx + dz * dz), far_m = K.far_seen() ? bush_far : plant_far;
        if (flat > far_m) return;
        const size_t c = size_t(q.kind) * kVariants + q.variant;
        const Crown& C = crowns_[c];
        const float h = height_of(q), r = std::max(C.rad * q.scale, 0.6f * h);
        const float d = std::sqrt(flat * flat + dy * dy);
        const uint32_t m0 = uint32_t(c) * 3;
        // The shadow lists take every plant near enough, IN VIEW OR NOT: one
        // behind the eye still casts in front of it.
        if (flat < near_cast) list[1].push_back({&q, m0 + (flat < cast1 ? 0u : 1u), die});
        if (K.bush() && flat < kMidCast) list[2].push_back({&q, m0 + (flat < cast2 ? 1u : 2u), die});
        if (K.bush() && flat < kLightCast) list[3].push_back({&q, m0 + 1, die});
        for (int p = 0; p < 6; ++p)
            if (planes[p][0] * q.x + planes[p][1] * (q.y + 0.5f * h) + planes[p][2] * q.z + planes[p][3] < -r) return;
        const float gone = std::min(1.0f, (far_m - flat) / (0.14f * far_m));
        if (die < 1.0f || gone < 1.0f) {
            const uint32_t lv = d < lod1 ? 0u : (d < lod2 || !K.bush()) ? 1u : 2u;
            list[0].push_back({&q, m0 + lv, std::max(0.004f, std::min(die, gone))});
            return;
        }
        // Between two levels both draw, on complementary halves of one dither.
        const float edge = d < 0.5f * (lod1 + lod2) ? lod1 : lod2;
        const uint32_t lo = edge == lod1 ? 0u : 1u;
        const float t = (d - edge * (1.0f - kLodBand)) / (edge * kLodBand);
        if (t <= 0.0f || (lo == 1 && !K.bush())) list[0].push_back({&q, m0 + lo, 1.0f});
        else if (t >= 1.0f) list[0].push_back({&q, m0 + lo + 1, 1.0f});
        else {
            list[0].push_back({&q, m0 + lo + 1, t});
            list[0].push_back({&q, m0 + lo, t - 1.0f});
        }
    };
    const float dens = look.density;
    for (const auto& t : tiles_) {
        const float tx = float(t.first.x) * kTileM, tz = float(t.first.z) * kTileM;
        const float ox = std::max(0.0f, std::max(tx - in.cam_pos[0], in.cam_pos[0] - tx - kTileM));
        const float oz = std::max(0.0f, std::max(tz - in.cam_pos[2], in.cam_pos[2] - tz - kTileM));
        const float near2 = ox * ox + oz * oz;
        if (near2 > bush_far * bush_far) continue;
        const bool small_too = near2 <= plant_far * plant_far;
        for (const Inst& q : t.second) {
            if (!small_too && !kinds_[q.kind].far_seen()) break;
            if (q.hidden || (!broken_.empty() && broken_.count(q.id))) continue;
            if (dens < 1.0f && q.r1 >= dens && !kinds_[q.kind].bush()) continue;
            consider(q, 1.0f);
        }
    }
    for (const Inst& q : extras_) consider(q, 1.0f);
    for (size_t k = 0; k < dying_.size();) {
        const float a = (now_ - dying_[k].t0) / kDieS;
        if (a >= 1.0f || a < 0.0f) { dying_[k] = dying_.back(); dying_.pop_back(); }
        else consider(dying_[k++].inst, std::max(0.004f, 1.0f - a));
    }

    auto shake_at = [&](uint64_t id, float t, float h, float* o) {
        o[0] = o[1] = 0.0f;
        if (shakes_.empty()) return;
        const auto it = shakes_.find(id);
        if (it == shakes_.end()) return;
        const float s = t - it->second.t0;
        if (s < 0.0f || s > 2.5f) return;
        const float a = 0.26f * h * std::exp(-s / 0.40f) * std::sin(6.2832f * 2.6f * s);
        o[0] = it->second.dx * a; o[1] = it->second.dz * a;
    };
    UndergrowthGpu* out = inst_cpu_[frame];
    size_t n = 0;
    for (int l = 0; l < 4; ++l) {
        std::sort(list[l].begin(), list[l].end(), [](const Draw& a, const Draw& b) { return a.model < b.model; });
        for (size_t k = 0; k < list[l].size() && n < kMaxInst; ++k) {
            const Draw& d = list[l][k];
            const Inst& q = *d.i;
            const Kind& K = kinds_[q.kind];
            const Crown& C = crowns_[size_t(q.kind) * kVariants + q.variant];
            UndergrowthGpu g = {};   // built here and copied: out is an upload heap, never read
            const float dying = d.fade > 0.0f && broken_.count(q.id) ? d.fade : 1.0f;
            g.pos[0] = q.x; g.pos[1] = q.y - 0.02f; g.pos[2] = q.z;
            g.scale = q.scale;
            // Yaw, then the lean of the ground: the turn that takes up to n.
            const float ln = std::sqrt(q.nx * q.nx + 1.0f + q.nz * q.nz);
            const float ux = q.nx / ln, uy = 1.0f / ln, uz = q.nz / ln;
            const float s = std::sqrt(2.0f * (1.0f + uy));
            const float t[4] = {uz / s, 0.0f, -ux / s, 0.5f * s};
            const float cy = std::cos(0.5f * q.yaw), sy = std::sin(0.5f * q.yaw);
            g.rot[0] = t[0] * cy - t[2] * sy;
            g.rot[1] = t[3] * sy;
            g.rot[2] = t[2] * cy + t[0] * sy;
            g.rot[3] = t[3] * cy;
            for (int c = 0; c < 3; ++c) g.tint[c] = K.tint[0][c] + (K.tint[1][c] - K.tint[0][c]) * q.r0;
            const float b = 0.90f + 0.20f * q.r1;
            for (float& c : g.tint) c *= b;
            g.fade = d.fade;
            // Coming apart, it settles as it goes.
            if (dying < 1.0f) g.pos[1] -= 0.35f * height_of(q) * (1.0f - dying);
            g.crown[0] = C.mid * q.scale; g.crown[1] = C.rad * q.scale; g.crown[2] = C.half * q.scale; g.crown[3] = C.dense;
            shake_at(q.id, now_, height_of(q), &g.shake[0]);
            shake_at(q.id, was_, height_of(q), &g.shake[2]);
            std::memcpy(out + n, &g, sizeof g);
            std::vector<Group>& gs = lists_[frame][l];
            if (gs.empty() || gs.back().model != d.model) gs.push_back({d.model, uint32_t(n), 0});
            ++gs.back().count;
            ++n;
            if (l == 0) { ++drawn_; tris_ += models_[d.model].count / 3; }
        }
    }
    for (auto it = shakes_.begin(); it != shakes_.end();) it = now_ - it->second.t0 > 3.0f || now_ < it->second.t0 ? shakes_.erase(it) : std::next(it);
    cpu_ms_ = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - cpu0).count();
}

void Undergrowth::bind(ID3D12GraphicsCommandList* cmd, UINT frame) {
    cmd->SetGraphicsRootSignature(root_.Get());
    cmd->SetGraphicsRootConstantBufferView(0, cb_[frame]->GetGPUVirtualAddress());
    cmd->SetGraphicsRootConstantBufferView(1, shadow_cb_[frame]);
    cmd->SetGraphicsRootDescriptorTable(3, heap_[frame]);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &vbv_);
    cmd->IASetIndexBuffer(&ibv_);
}

void Undergrowth::record_shadow(ID3D12GraphicsCommandList* cmd, UINT frame, Cast which, const float light_vp[16]) {
    const std::vector<Group>& gs = lists_[frame][which == Cast::Near ? 1 : which == Cast::Mid ? 2 : 3];
    if (!ready_ || gs.empty()) return;
    bind(cmd, frame);
    cmd->SetPipelineState(shadow_pso_.Get());
    cmd->SetGraphicsRoot32BitConstants(4, 16, light_vp, 0);
    for (const Group& g : gs) {
        cmd->SetGraphicsRootShaderResourceView(2, inst_[frame]->GetGPUVirtualAddress() + UINT64(g.first) * sizeof(UndergrowthGpu));
        cmd->DrawIndexedInstanced(models_[g.model].count, g.count, models_[g.model].first, 0, 0);
    }
}

void Undergrowth::record(ID3D12GraphicsCommandList* cmd, UINT frame) {
    const std::vector<Group>& gs = lists_[frame][0];
    if (!ready_ || gs.empty()) return;
    bind(cmd, frame);
    for (int pass = 0; pass < 2; ++pass) {
        cmd->SetPipelineState(pass ? colour_pso_.Get() : depth_pso_.Get());
        cmd->SetGraphicsRoot32BitConstant(4, pass ? 0u : 1u, 16);   // 1: depth alone, no light worked out
        for (const Group& g : gs) {
            cmd->SetGraphicsRootShaderResourceView(2, inst_[frame]->GetGPUVirtualAddress() + UINT64(g.first) * sizeof(UndergrowthGpu));
            cmd->DrawIndexedInstanced(models_[g.model].count, g.count, models_[g.model].first, 0, 0);
        }
    }
}

}  // namespace engine

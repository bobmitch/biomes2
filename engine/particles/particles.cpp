#include "engine/particles/particles.h"
#include "engine/render/scene_targets.h"

#include "engine/particles/particle_sort.h"
#include "engine/render/dred.h"

#include "engine/render/shader_compile.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace engine {

const float Particles::kGroupMerge = 2.0f;

namespace {

// Must match KindGpu in particles.hlsl.
struct KindGpu {
    float forces[4];     // gravity 0/1, drag per s, buoyancy, wind 0/1
    float bounce[4];     // restitution, friction, collide mode, draw mode
    float size_life[4];  // size lo, hi, life lo, hi
    float emit[4];       // shape, half angle (rad), speed lo, hi
    float colour[4];
    float slice[4];      // begin, ring, first light group, group count
    float hit[4];        // on_hit kind (-1 none), chance, count lo, hi
    float extra[4];      // flutter m/s^2, the row's emitter radius, cut, light mode
};
static_assert(sizeof(KindGpu) == 128, "KindGpu must match the shader");

// A HitEvent in particle_common.hlsli.
struct HitEventGpu { float pos[3]; unsigned kind; float nrm[3]; unsigned seed; };
static_assert(sizeof(HitEventGpu) == 32, "HitEvent must match the shader");
const unsigned kMaxHits = 256;        // particles.hlsl kMaxHits
const unsigned kMaxHitSpawn = 8;      // ...and kMaxHitSpawn

// particles::Draw and PT_MODE_* are mapped onto each other, so a mode
// added to either must be added here -- and in ONE place, now that the
// CPU packs a kind word of its own (ADR-014 decision 1) as well as the
// kind table.
float draw_code(particles::Draw d) {
    switch (d) {
        case particles::Draw::Cutout:   return float(PT_MODE_CUTOUT);
        case particles::Draw::Additive: return float(PT_MODE_ADDITIVE);
        case particles::Draw::Cloud:    return float(PT_MODE_CLOUD);
        case particles::Draw::Flame:    return float(PT_MODE_FLAME);
        case particles::Draw::Glint:    return float(PT_MODE_GLINT);
        case particles::Draw::Spray:    return float(PT_MODE_SPRAY);
        default:                        return float(PT_MODE_TRANSLUCENT);
    }
}

float collide_code(particles::Collide c) {
    switch (c) {
        case particles::Collide::None: return 0.0f;
        case particles::Collide::Bounce: return 1.0f;
        case particles::Collide::Stick: return 2.0f;
        default: return 3.0f;
    }
}
float shape_code(particles::EmitShape s) {
    switch (s) {
        case particles::EmitShape::Point: return 0.0f;
        case particles::EmitShape::Cone: return 1.0f;
        case particles::EmitShape::Sphere: return 2.0f;
        default: return 3.0f;
    }
}

bool make_buffer(ID3D12Device* d, Microsoft::WRL::ComPtr<ID3D12Resource>& out,
                 size_t bytes, D3D12_HEAP_TYPE heap, bool uav,
                 D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = heap;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = bytes < 256 ? 256 : bytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    // A buffer bound through a ROOT UAV must carry this flag: root
    // descriptors are not bounds checked and there is no debug layer here,
    // so a missing flag shows up as DEVICE_HUNG (CLAUDE.md).
    rd.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                   : D3D12_RESOURCE_FLAG_NONE;
    return SUCCEEDED(d->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                state, nullptr, IID_PPV_ARGS(&out)));
}

}  // namespace

bool Particles::init(ID3D12Device* device, const particles::ParticleTable& table,
                     ID3D12RootSignature* mesh_root, std::string& error) {
    device_ = device;
    table_ = table;
    begin_.clear();
    cursor_.clear();

    // The pool is the sum of the kinds' budgets; the table's global cap is
    // the ceiling on that sum, which is what makes it mean anything.
    long long sum = 0;
    first_group_.clear();
    group_count_ = 0;
    for (const particles::ParticleKind& k : table_.kinds) {
        begin_.push_back(int(sum));
        cursor_.push_back(0u);
        sum += k.budget;   // an ambient row's is 0: it owns no pool
        // Each lighting kind owns a contiguous run of group slots, as it
        // owns a run of the pool: one light per group (decision 7).
        first_group_.push_back(int(group_count_));
        if (k.light.mode != particles::LightMode::None) group_count_ += UINT(k.light.max_lights);
    }
    if (group_count_ > UINT(particles::kMaxGroupsTotal)) {
        error = "particles: the kinds' light.max_lights sum to " + std::to_string(group_count_) +
                ", over kMaxGroupsTotal";
        return false;
    }
    group_cpu_.assign(size_t(group_count_), GroupCpu());
    last_groups_.assign(size_t(group_count_), GroupLight());
    if (sum > table_.total_budget) {
        error = "particles: the per-kind budgets sum to " + std::to_string(sum) +
                ", over the global budget.total of " + std::to_string(table_.total_budget);
        return false;
    }
    if (sum <= 0) { error = "particles: an empty pool"; return false; }
    pool_size_ = UINT(sum);
    // Does any row want the translucent pass? If none does, the renderer
    // never records it, and the shipping world pays nothing for a pass it
    // has no rows for (docs/adr-013 phase 1).
    any_translucent_ = false;
    int trans_budget = 0;
    for (const particles::ParticleKind& k : table_.kinds)
        if (k.draw == particles::Draw::Translucent) {
            any_translucent_ = true;
            trans_budget += k.budget;
        }
    // THE SORT'S CAP IS REFUSED AT LOAD, NOT CLAMPED AT RUN TIME (docs/
    // adr-013 decision 2). The sort is one workgroup in groupshared;
    // past kTransSortN it becomes a multi-dispatch ping-pong, which is a
    // different and much larger piece of work. So the limit is a decision
    // and the table is held to it here -- where it can be read and fixed --
    // rather than discovered later as elements silently going missing.
    // This layer has clamped in silence once already (`kMaxPerBurst` was 64
    // and a row asking for more was cut without a word, so the table lied
    // about its own numbers).
    if (trans_budget > int(kTransSortN)) {
        error = "particles: the translucent budgets sum to " + std::to_string(trans_budget) +
                ", over the sort's cap of " + std::to_string(int(kTransSortN)) +
                " (engine/particles/particle_sort.h says why)";
        return false;
    }
    // BIOMES_TRANS_ALWAYS=1 holds the pass open with nothing alive, which
    // is how a hang that only shows over thousands of PRESENTED frames is
    // reproduced headlessly: --walk with this set records the pass every
    // frame, exactly as the window did before the liveness gate.
    trans_always_ = std::getenv("BIOMES_TRANS_ALWAYS") != nullptr;

    std::vector<KindGpu> gpu(table_.kinds.size());
    for (size_t i = 0; i < table_.kinds.size(); ++i) {
        const particles::ParticleKind& k = table_.kinds[i];
        KindGpu& g = gpu[i];
        g.forces[0] = k.gravity ? 1.0f : 0.0f;
        g.forces[1] = k.drag_on ? k.drag : 0.0f;
        g.forces[2] = k.buoyant ? k.buoyancy : 0.0f;
        g.forces[3] = k.wind ? 1.0f : 0.0f;
        g.bounce[0] = k.restitution;
        g.bounce[1] = k.friction;
        g.bounce[2] = collide_code(k.collide);
        // The DRAW MODE as a code; the spawn packs it into three bits of
        // the particle's KIND word (PT_MODE_SHIFT). This is the ONE place
        g.bounce[3] = draw_code(k.draw);
        g.size_life[0] = k.size_m.lo; g.size_life[1] = k.size_m.hi;
        g.size_life[2] = k.life_s.lo; g.size_life[3] = k.life_s.hi;
        g.emit[0] = shape_code(k.emit.shape);
        g.emit[1] = k.emit.half_angle_deg * 3.14159265f / 180.0f;
        g.emit[2] = k.emit.speed.lo; g.emit[3] = k.emit.speed.hi;
        g.colour[0] = k.colour[0]; g.colour[1] = k.colour[1];
        g.colour[2] = k.colour[2];
        // The spare colour slot carries a CLOUD mote's thickness, which
        // the spawn packs into six bits of the particle's kind word.
        g.colour[3] = k.opacity;
        g.slice[0] = float(begin_[i]); g.slice[1] = float(k.budget);
        g.slice[2] = float(first_group_[i]);
        g.slice[3] = float(k.light.mode == particles::LightMode::None ? 0 : k.light.max_lights);
        // The on_hit target's own emit.count decides how many a hit throws,
        // because that is the spawning kind's business, not the striker's.
        g.hit[0] = float(k.on_hit.kind);
        g.hit[1] = k.on_hit.chance;
        if (k.on_hit.kind >= 0) {
            const particles::ParticleKind& t = table_.kinds[size_t(k.on_hit.kind)];
            g.hit[2] = t.emit.count.lo;
            g.hit[3] = t.emit.count.hi;
        } else {
            g.hit[2] = g.hit[3] = 0.0f;
        }
        g.extra[0] = k.flutter_on ? k.flutter : 0.0f;
        g.extra[1] = k.emit_radius_m;
        // The cut bits: a cutout kind's shape, a translucent kind's card.
        // ... and a spray kind's, 0 a sheet and 1 mist.
        g.extra[2] = k.draw == particles::Draw::Translucent
                         ? float(int(k.card))
                         : k.draw == particles::Draw::Spray
                         ? (k.card == particles::Card::Mist ? 1.0f : 0.0f)
                         : float(int(k.cut));   // Cut's order is PT_CUT_*'s
        g.extra[3] = k.light.mode == particles::LightMode::None
                         ? 0.0f
                         : (k.light.mode == particles::LightMode::Group ? 1.0f : 2.0f);
    }

    ComPtr<ID3DBlob> cs_spawn, cs_int, cs_reset, cs_hit, cs_group;
    if (!compile_shader("engine/particles/shaders/particles.hlsl", "cs_group_light",
                        "cs_5_1", cs_group, error) ||
        !compile_shader("engine/particles/shaders/particles.hlsl", "cs_spawn",
                        "cs_5_1", cs_spawn, error) ||
        !compile_shader("engine/particles/shaders/particles.hlsl", "cs_integrate",
                        "cs_5_1", cs_int, error) ||
        !compile_shader("engine/particles/shaders/particles.hlsl", "cs_hit_reset",
                        "cs_5_1", cs_reset, error) ||
        !compile_shader("engine/particles/shaders/particles.hlsl", "cs_hit_spawn",
                        "cs_5_1", cs_hit, error))
        return false;

    // b0 as 24 root constants (the Sim cbuffer), t0/t1 and u0 as root
    // descriptors, t2/t3 as a table the caller points at the near field's
    // volumes. 24 + 2 + 2 + 2 + 2 = 32 of the 64 DWORDs.
    D3D12_DESCRIPTOR_RANGE world_range = {};
    world_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    world_range.NumDescriptors = 2;
    world_range.BaseShaderRegister = 2;
    D3D12_ROOT_PARAMETER rp[8] = {};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[0].Constants.Num32BitValues = 24;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    rp[2].Descriptor.ShaderRegister = 1;
    rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    rp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[4].DescriptorTable.NumDescriptorRanges = 1;
    rp[4].DescriptorTable.pDescriptorRanges = &world_range;
    rp[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;   // the ring cursors
    rp[5].Descriptor.ShaderRegister = 1;
    rp[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;   // the hit events
    rp[6].Descriptor.ShaderRegister = 2;
    rp[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;   // the light groups
    rp[7].Descriptor.ShaderRegister = 3;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 8;
    rsd.pParameters = rp;
    ComPtr<ID3DBlob> rsb, rse;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsb, &rse))) {
        error = "particles: D3D12SerializeRootSignature failed";
        return false;
    }
    if (FAILED(device_->CreateRootSignature(0, rsb->GetBufferPointer(), rsb->GetBufferSize(),
                                            IID_PPV_ARGS(&root_)))) {
        error = "particles: CreateRootSignature failed";
        return false;
    }
    auto pso = [&](ID3DBlob* cs, ComPtr<ID3D12PipelineState>& p) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = root_.Get();
        pd.CS.pShaderBytecode = cs->GetBufferPointer();
        pd.CS.BytecodeLength = cs->GetBufferSize();
        return SUCCEEDED(device_->CreateComputePipelineState(&pd, IID_PPV_ARGS(&p)));
    };
    if (!pso(cs_spawn.Get(), spawn_pso_) || !pso(cs_int.Get(), integrate_pso_) ||
        !pso(cs_reset.Get(), hit_reset_pso_) || !pso(cs_hit.Get(), hit_spawn_pso_) ||
        !pso(cs_group.Get(), group_pso_)) {
        error = "particles: CreateComputePipelineState failed";
        return false;
    }

    if (!make_buffer(device_.Get(), kinds_, gpu.size() * sizeof(KindGpu),
                     D3D12_HEAP_TYPE_UPLOAD, false, D3D12_RESOURCE_STATE_GENERIC_READ) ||
        !make_buffer(device_.Get(), reqs_buf_[0], kMaxRequests * sizeof(Req),
                     D3D12_HEAP_TYPE_UPLOAD, false, D3D12_RESOURCE_STATE_GENERIC_READ) ||
        !make_buffer(device_.Get(), reqs_buf_[1], kMaxRequests * sizeof(Req),
                     D3D12_HEAP_TYPE_UPLOAD, false, D3D12_RESOURCE_STATE_GENERIC_READ) ||
        !make_buffer(device_.Get(), pool_, size_t(pool_size_) * sizeof(Readback),
                     D3D12_HEAP_TYPE_DEFAULT, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) ||
        !make_buffer(device_.Get(), readback_, size_t(pool_size_) * sizeof(Readback),
                     D3D12_HEAP_TYPE_READBACK, false, D3D12_RESOURCE_STATE_COPY_DEST) ||
        // One cursor a kind, and one more slot for the hit counter.
        !make_buffer(device_.Get(), cursor_buf_, (table_.kinds.size() + 1) * sizeof(unsigned),
                     D3D12_HEAP_TYPE_DEFAULT, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) ||
        !make_buffer(device_.Get(), hits_, size_t(kMaxHits) * sizeof(HitEventGpu),
                     D3D12_HEAP_TYPE_DEFAULT, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) ||
        // One entry per light group, and a readback a frame in flight. A
        // table with no lighting kind still gets the minimum 256 bytes,
        // which is simpler than a null everywhere it is bound.
        !make_buffer(device_.Get(), groups_,
                     size_t((std::max)(group_count_, 1u)) * sizeof(GroupLight),
                     D3D12_HEAP_TYPE_DEFAULT, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)) {
        error = "particles: buffer creation failed";
        return false;
    }
    // The CPU-owned slice's staging (decision 1). Sized for the whole
    // pool so no kind can outgrow it; 48 bytes a record makes it small
    // beside the pool itself.
    for (UINT i = 0; i < kFrames; ++i)
        if (!make_buffer(device_.Get(), cpu_up_[i], size_t(pool_size_) * sizeof(Readback),
                         D3D12_HEAP_TYPE_UPLOAD, false, D3D12_RESOURCE_STATE_GENERIC_READ)) {
            error = "particles: cpu slice staging";
            return false;
        }
    for (UINT i = 0; i < kFrames; ++i)
        if (!make_buffer(device_.Get(), groups_rb_[i],
                         size_t((std::max)(group_count_, 1u)) * sizeof(GroupLight),
                         D3D12_HEAP_TYPE_READBACK, false, D3D12_RESOURCE_STATE_COPY_DEST)) {
            error = "particles: group readback creation failed";
            return false;
        }
    void* p = nullptr;
    D3D12_RANGE none = {0, 0};
    if (FAILED(kinds_->Map(0, &none, &p))) { error = "particles: kind upload Map failed"; return false; }
    std::memcpy(p, gpu.data(), gpu.size() * sizeof(KindGpu));
    kinds_->Unmap(0, nullptr);

    // The draw, on the terrain's root signature. No input layout and no
    // vertex buffer: six vertex ids make the quad and SV_InstanceID walks
    // the pool, so a dead slot costs one degenerate triangle.
    if (mesh_root) {
        ComPtr<ID3DBlob> vs, ps;
        if (!compile_shader("engine/particles/shaders/particles_draw.hlsl", "vs_particle",
                            "vs_5_1", vs, error) ||
            !compile_shader("engine/particles/shaders/particles_draw.hlsl", "ps_particle",
                            "ps_5_1", ps, error))
            return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = mesh_root;
        pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
            pd.BlendState.RenderTarget[i].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pd.SampleMask = UINT_MAX;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        scene_targets::declare(pd);   // direct, ambient, the puddle mask, motion
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&draw_pso_)))) {
            error = "particles: CreateGraphicsPipelineState failed";
            return false;
        }

        // The additive pass, for emissive kinds. It runs AFTER the cutout
        // one and tests against the depth that wrote, with no depth write
        // of its own: a glow should not occlude what is behind it.
        // Additive is commutative, so this pass needs no sorting either --
        // which is the other half of why the layer sorts nothing at all
        // (decision 13).
        ComPtr<ID3DBlob> ps_add, vs_add;
        if (!compile_shader("engine/particles/shaders/particles_draw.hlsl", "vs_particle_add",
                            "vs_5_1", vs_add, error) ||
            !compile_shader("engine/particles/shaders/particles_draw.hlsl", "ps_particle_add",
                            "ps_5_1", ps_add, error))
            return false;
        // A FRESH desc, not the cutout one mutated. The first version
        // mutated it and the pass drew nothing at all -- not its pixel
        // shader, which was proved never to run, and not the blend, which
        // was proved innocent by disabling it (CLAUDE.md has the
        // bisection). Every field is set here instead of inherited,
        // because "the same as that one except" is exactly the shape of
        // bug that cost a day.
        D3D12_GRAPHICS_PIPELINE_STATE_DESC ad = {};
        ad.pRootSignature = mesh_root;
        ad.VS = {vs_add->GetBufferPointer(), vs_add->GetBufferSize()};
        ad.PS = {ps_add->GetBufferPointer(), ps_add->GetBufferSize()};
        ad.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        ad.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        ad.RasterizerState.DepthClipEnable = TRUE;
        ad.BlendState.AlphaToCoverageEnable = FALSE;
        ad.BlendState.IndependentBlendEnable = FALSE;
        for (UINT i = 0; i < D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
            D3D12_RENDER_TARGET_BLEND_DESC& rt = ad.BlendState.RenderTarget[i];
            rt.BlendEnable = TRUE;
            rt.LogicOpEnable = FALSE;
            rt.SrcBlend = D3D12_BLEND_ONE;
            rt.DestBlend = D3D12_BLEND_ONE;
            rt.BlendOp = D3D12_BLEND_OP_ADD;
            // Alpha adds zero: the direct target's contact-shadow mask and
            // the ambient target's AO factor belong to whatever surface is
            // behind, and a glow in the air has no business changing them.
            rt.SrcBlendAlpha = D3D12_BLEND_ONE;
            rt.DestBlendAlpha = D3D12_BLEND_ONE;
            rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            rt.LogicOp = D3D12_LOGIC_OP_NOOP;
            rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }
        ad.DepthStencilState.DepthEnable = TRUE;
        ad.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        ad.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        ad.DepthStencilState.StencilEnable = FALSE;
        ad.SampleMask = UINT_MAX;
        ad.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        scene_targets::declare(ad, false, true);   // direct, ambient, the puddle mask, motion
        ad.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        ad.SampleDesc.Count = 1;
        if (FAILED(device_->CreateGraphicsPipelineState(&ad, IID_PPV_ARGS(&draw_add_pso_)))) {
            error = "particles: additive CreateGraphicsPipelineState failed";
            return false;
        }
        // The FLAME CARDS: the additive pass's state exactly, their own
        // shaders. Only the shaders change -- the desc above was built
        // fresh, field by field, and stays so.
        ComPtr<ID3DBlob> vs_card, ps_card;
        if (!compile_shader("engine/particles/shaders/flame_cards.hlsl", "vs_flame_card", "vs_5_1", vs_card, error) ||
            !compile_shader("engine/particles/shaders/flame_cards.hlsl", "ps_flame_card", "ps_5_1", ps_card, error))
            return false;
        ad.VS = {vs_card->GetBufferPointer(), vs_card->GetBufferSize()};
        ad.PS = {ps_card->GetBufferPointer(), ps_card->GetBufferSize()};
        // ...except the blend on the three colour targets: a flame is not a
        // pure glow, it hides part of what is behind it. PREMULTIPLIED: the
        // shader's colour is added and the target keeps (1 - its alpha), the
        // card's OPACITY -- for the direct and ambient light behind it alike,
        // and the puddle's reflection. The targets' own alpha (the contact
        // shadow mask, the AO factor, the sky marker) is the surface's and is
        // kept. Over open SKY nothing is hidden: the composite adds the sky
        // there, after this.
        for (UINT i = 0; i < 3; ++i) {
            D3D12_RENDER_TARGET_BLEND_DESC& rt = ad.BlendState.RenderTarget[i];
            rt.SrcBlend = D3D12_BLEND_ONE;
            rt.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            rt.SrcBlendAlpha = D3D12_BLEND_ZERO;
            rt.DestBlendAlpha = D3D12_BLEND_ONE;
        }
        if (FAILED(device_->CreateGraphicsPipelineState(&ad, IID_PPV_ARGS(&cards_pso_)))) {
            error = "particles: flame card CreateGraphicsPipelineState failed";
            return false;
        }
        for (UINT i = 0; i < kFrames; ++i) {
            if (!make_buffer(device_.Get(), cards_up_[i], size_t(kMaxFlameCards) * sizeof(FlameCard),
                             D3D12_HEAP_TYPE_UPLOAD, false, D3D12_RESOURCE_STATE_GENERIC_READ)) {
                error = "particles: flame card buffer";
                return false;
            }
            D3D12_RANGE nr = {0, 0};
            if (FAILED(cards_up_[i]->Map(0, &nr, reinterpret_cast<void**>(&cards_cpu_[i])))) {
                error = "particles: flame card Map";
                return false;
            }
        }
    }

    ready_ = true;
    return true;
}

int Particles::emit(int kind, const float pos[3], const float dir[3], float radius, float size,
                    int count_override) {
    if (!ready_ || kind < 0 || size_t(kind) >= table_.kinds.size()) return 0;
    // An AMBIENT kind owns no pool slots and has no spawn moment at all
    // (ADR-008 decision 5): it is a field, not an event, and AmbientField
    // draws it. Emitting one is a caller's mistake, not a quiet no-op, but
    // it is a cheap one to absorb.
    if (table_.kinds[size_t(kind)].layer != particles::Layer::Ballistic) return 0;
    // The queue's own cap, the trample map's rule: `add` stops when full,
    // so whoever emitted first this frame wins rather than the last.
    if (reqs_.size() >= kMaxRequests) return 0;
    const particles::ParticleKind& k = table_.kinds[size_t(kind)];

    seed_ = seed_ * 1664525u + 1013904223u;
    const float u = float(seed_ >> 8) / 16777216.0f;
    int count = int(k.emit.count.lo + u * (k.emit.count.hi - k.emit.count.lo) + 0.5f);
    // A running emitter that knows its own RATE asks for a count rather
    // than queueing a burst per particle: a request costs a dispatch of
    // kMaxPerBurst threads whatever it holds, and the queue is shared.
    if (count_override > 0) count = count_override;
    if (count < 1) count = 1;
    if (count > int(kMaxPerBurst)) count = int(kMaxPerBurst);
    if (count > k.budget) count = k.budget;
    // A translucent burst keeps the pass recorded until the longest life
    // this row can roll has run out (any_translucent() says why).
    if (k.draw == particles::Draw::Translucent && k.life_s.hi > trans_live_s_)
        trans_live_s_ = k.life_s.hi;

    float d[3] = {dir[0], dir[1], dir[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len > 1e-6f) { d[0] /= len; d[1] /= len; d[2] /= len; }
    else { d[0] = 0.0f; d[1] = 1.0f; d[2] = 0.0f; }

    Req r = {};
    r.pos_seed[0] = pos[0]; r.pos_seed[1] = pos[1]; r.pos_seed[2] = pos[2];
    std::memcpy(&r.pos_seed[3], &seed_, 4);
    r.dir_count[0] = d[0]; r.dir_count[1] = d[1]; r.dir_count[2] = d[2];
    r.dir_count[3] = float(count);
    // The slot is the GPU's to pick now: cs_integrate has to allocate too
    // (on_hit), and two allocators on one ring is a race.
    r.kind = unsigned(kind);
    // Negative asks for the row's own default: the emitter usually knows
    // its own size, but a caller that does not should not have to invent
    // one (particles.hlsl says why it is the emitter's and not the kind's).
    r.radius = radius < 0.0f ? k.emit_radius_m : radius;
    // WHICH LIGHT GROUP, if this kind lights at all (decision 7). The CPU
    // decides it here because here is where the EMITTER is known, and an
    // emitter is the thing being grouped: two campfires throwing the same
    // spark row want a light each, where one centroid over the kind would
    // hang in the air between them.
    r.group = k.light.mode == particles::LightMode::None
                  ? 0u
                  : unsigned(pick_group(kind, pos));
    // HOW BIG, as a share of the row's own size_m: the EMITTER's, as the
    // radius is. A torch's flame is a third of a campfire's.
    r.size = size > 0.0f ? size : 1.0f;
    r.vel[3] = 1.0f;    // a plain burst: at rest, the row's own speeds
    r.span[3] = 1.0f;   // ... from a point, for the row's own lives
    if (k.draw == particles::Draw::Spray) spray_live_s_ = (std::max)(spray_live_s_, k.life_s.hi);
    reqs_.push_back(r);
    return count;
}

int Particles::emit_jet(int kind, const Jet& j) {
    if (j.count < 1) return 0;
    const int n = emit(kind, j.pos, j.dir, j.radius, j.size, j.count);
    if (n <= 0) return 0;
    Req& r = reqs_.back();
    for (int k = 0; k < 3; ++k) { r.vel[k] = j.carry[k]; r.span[k] = j.span[k]; }
    r.vel[3] = j.speed;
    r.span[3] = j.life;
    const particles::ParticleKind& pk = table_.kinds[size_t(kind)];
    if (pk.draw == particles::Draw::Spray) spray_live_s_ = (std::max)(spray_live_s_, pk.life_s.hi * j.life);
    return n;
}

void Particles::packed_words(int kind, unsigned& kind_word, unsigned& colour_word) const {
    kind_word = 0; colour_word = 0;
    if (kind < 0 || kind >= int(table_.kinds.size())) return;
    const particles::ParticleKind& k = table_.kinds[size_t(kind)];
    const unsigned op = unsigned((std::min)(1.0f, (std::max)(0.0f, k.opacity)) *
                                 float(PT_OPACITY_MASK) + 0.5f) & PT_OPACITY_MASK;
    kind_word = (unsigned(kind) & PT_KIND_MASK) |
                ((k.draw == particles::Draw::Translucent
                      ? (unsigned(k.card) & 7u)
                      : unsigned(k.cut))
                 << PT_CUT_SHIFT) |
                (op << PT_OPACITY_SHIFT) |
                ((unsigned(draw_code(k.draw) + 0.5f) & PT_MODE_MASK) << PT_MODE_SHIFT);
    // pt_pack_rgb, in C++: 10:10:10, the colour already linear.
    unsigned q[3];
    for (int i = 0; i < 3; ++i)
        q[i] = unsigned((std::min)(1.0f, (std::max)(0.0f, k.colour[i])) * 1023.0f + 0.5f);
    colour_word = q[0] | (q[1] << 10) | (q[2] << 20);
}

void Particles::write_cpu_slice(int kind, const void* records, int count) {
    cpu_kind_ = kind;
    // ...AND THE TRANSLUCENT PASS IS KEPT ALIVE. `emit` sets this for the
    // GPU's own kinds, and a CPU-owned kind never goes through it -- so
    // without this the pass is gated off and the elements are stepped,
    // sorted, shadowed and never drawn.
    if (count > 0 && kind >= 0 && kind < int(table_.kinds.size())) {
        const float life = table_.kinds[size_t(kind)].life_s.hi;
        if (table_.kinds[size_t(kind)].draw == particles::Draw::Translucent &&
            life > trans_live_s_)
            trans_live_s_ = life;
    }
    cpu_pending_.assign(size_t((std::max)(count, 0)) * sizeof(Readback), 0);
    if (count > 0 && records) std::memcpy(cpu_pending_.data(), records, cpu_pending_.size());
}

void Particles::record(ID3D12GraphicsCommandList* cmd, const Frame& f,
                       D3D12_GPU_DESCRIPTOR_HANDLE world) {
    // ...and it runs down here, on the simulation's own clock, so a frozen
    // capture (--post-dt 0) holds the pass open exactly as it holds the
    // elements still.
    if (trans_live_s_ > 0.0f) {
        trans_live_s_ -= f.dt;
        if (trans_live_s_ < 0.0f) trans_live_s_ = 0.0f;
    }
    if (spray_live_s_ > 0.0f) spray_live_s_ = (std::max)(0.0f, spray_live_s_ - f.dt);
    if (!ready_) return;

    const UINT nreq = UINT(reqs_.size());
    ID3D12Resource* const reqs_buf = reqs_buf_[f.index % kFrames].Get();
    if (nreq) {
        void* p = nullptr;
        D3D12_RANGE none = {0, 0};
        if (SUCCEEDED(reqs_buf->Map(0, &none, &p))) {
            std::memcpy(p, reqs_.data(), reqs_.size() * sizeof(Req));
            reqs_buf->Unmap(0, nullptr);
        }
    }

    struct Sim {
        float dt_time[4];
        float wind_dir_drift[4];
        float wind[4];
        int nf_origin[4];
        int nf_dims[4];
        unsigned counts[4];
    } sim = {};
    sim.dt_time[0] = f.dt;
    sim.dt_time[1] = f.time;
    sim.dt_time[2] = f.sea_level;
    sim.dt_time[3] = f.sea_on ? 1.0f : 0.0f;
    sim.wind_dir_drift[0] = f.wind_dir[0]; sim.wind_dir_drift[1] = f.wind_dir[1];
    sim.wind_dir_drift[2] = f.drift[0];    sim.wind_dir_drift[3] = f.drift[1];
    sim.wind[0] = f.wind_speed; sim.wind[1] = f.gust;
    sim.wind[2] = f.cover_from; sim.wind[3] = f.cover_to;
    for (int i = 0; i < 3; ++i) { sim.nf_origin[i] = f.nf_origin[i]; sim.nf_dims[i] = f.nf_dims[i]; }
    sim.nf_origin[3] = f.bound;
    sim.counts[0] = nreq;
    sim.counts[1] = kMaxPerBurst;
    sim.counts[2] = pool_size_;
    sim.counts[3] = unsigned(table_.kinds.size());   // the hit counter's slot

    // THE CPU-OWNED SLICE GOES IN FIRST (docs/adr-014 decision 1), before
    // anything this frame reads the pool. A straight copy into the kind's
    // contiguous ring: no shader, and `cs_integrate` skips the slice, so
    // what the CPU stepped is exactly what the draw sees.
    if (cpu_kind_ >= 0 && cpu_kind_ < int(table_.kinds.size()) && cpu_up_[f.index % kFrames]) {
        const size_t begin = size_t(begin_[size_t(cpu_kind_)]);
        const size_t ring = size_t(table_.kinds[size_t(cpu_kind_)].budget);
        size_t n = cpu_pending_.size() / sizeof(Readback);
        if (n > ring) n = ring;
        ID3D12Resource* up = cpu_up_[f.index % kFrames].Get();
        void* dst = nullptr;
        D3D12_RANGE none = {0, 0};
        if (SUCCEEDED(up->Map(0, &none, &dst))) {
            // The WHOLE ring is written, not just the live elements: the
            // tail has to be cleared or dead slots keep last frame's
            // records and the draw shows elements the CPU has forgotten.
            std::memset(dst, 0, ring * sizeof(Readback));
            if (n) std::memcpy(dst, cpu_pending_.data(), n * sizeof(Readback));
            up->Unmap(0, nullptr);
            D3D12_RESOURCE_BARRIER tb = {};
            tb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            tb.Transition.pResource = pool_.Get();
            tb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            tb.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            tb.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            cmd->ResourceBarrier(1, &tb);
            cmd->CopyBufferRegion(pool_.Get(), begin * sizeof(Readback), up, 0,
                                  ring * sizeof(Readback));
            std::swap(tb.Transition.StateBefore, tb.Transition.StateAfter);
            cmd->ResourceBarrier(1, &tb);
        }
    }

    cmd->SetComputeRootSignature(root_.Get());
    cmd->SetComputeRoot32BitConstants(0, 24, &sim, 0);
    cmd->SetComputeRootShaderResourceView(1, kinds_->GetGPUVirtualAddress());
    cmd->SetComputeRootShaderResourceView(2, reqs_buf->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(3, pool_->GetGPUVirtualAddress());
    if (world.ptr) cmd->SetComputeRootDescriptorTable(4, world);
    cmd->SetComputeRootUnorderedAccessView(5, cursor_buf_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(6, hits_->GetGPUVirtualAddress());
    cmd->SetComputeRootUnorderedAccessView(7, groups_->GetGPUVirtualAddress());

    D3D12_RESOURCE_BARRIER uav = {};
    uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    uav.UAV.pResource = pool_.Get();

    D3D12_RESOURCE_BARRIER cuav = {};
    cuav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    cuav.UAV.pResource = cursor_buf_.Get();

    // Last frame's hit count goes before anything can add to it.
    cmd->SetPipelineState(hit_reset_pso_.Get());
    cmd->Dispatch(1, 1, 1);
    cmd->ResourceBarrier(1, &cuav);

    if (nreq) {
        cmd->SetPipelineState(spawn_pso_.Get());
        cmd->Dispatch((nreq * kMaxPerBurst + 63) / 64, 1, 1);
        // The integrate reads what the spawn wrote.
        cmd->ResourceBarrier(1, &uav);
    }
    cmd->SetPipelineState(integrate_pso_.Get());
    cmd->Dispatch((pool_size_ + 63) / 64, 1, 1);
    // on_hit spawns in a pass of its OWN, after this one: a particle
    // written into a slot another thread is still integrating would tear a
    // store that nothing makes atomic.
    cmd->ResourceBarrier(1, &uav);
    cmd->ResourceBarrier(1, &cuav);
    cmd->SetPipelineState(hit_spawn_pso_.Get());
    cmd->Dispatch((kMaxHits * kMaxHitSpawn + 63) / 64, 1, 1);
    cmd->ResourceBarrier(1, &uav);

    // The light groups, LAST, so they describe the pool as this frame
    // leaves it, and copied out for the CPU to read when this frame index
    // comes round again. One thread group per slot; kinds that cast no
    // light return on their first instruction.
    if (group_count_) {
        cmd->SetPipelineState(group_pso_.Get());
        cmd->Dispatch(UINT(table_.kinds.size()), UINT(particles::kMaxLightGroups), 1);
        D3D12_RESOURCE_BARRIER gb = {};
        gb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        gb.Transition.pResource = groups_.Get();
        gb.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        gb.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        gb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &gb);
        const UINT slot = f.index % kFrames;
        cmd->CopyBufferRegion(groups_rb_[slot].Get(), 0, groups_.Get(), 0,
                              UINT64(group_count_) * sizeof(GroupLight));
        std::swap(gb.Transition.StateBefore, gb.Transition.StateAfter);
        cmd->ResourceBarrier(1, &gb);
        groups_pending_[slot] = true;
    }
    ++frames_;
    reqs_.clear();
}

// The pool is a UAV between frames; a draw reads it as an SRV, so it is
// handed over and handed back around each one. Without the transition the
// read is undefined and this machine has no debug layer to say so.
void Particles::pool_for_draw(ID3D12GraphicsCommandList* cmd, bool to_srv) {
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = pool_.Get();
    b.Transition.StateBefore = to_srv ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS
                                      : (D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                         D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    b.Transition.StateAfter = to_srv ? (D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
                                     : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &b);
}

// Both passes walk the WHOLE pool and each drops what is not its own (the
// draw mode rides in the particle, see particle_common.hlsli). Two passes
// over a few thousand instances of six vertices is nothing against keeping
// two lists sorted by a mode that never changes.
void Particles::record_draw(ID3D12GraphicsCommandList* cmd) {
    if (!ready_ || !draw_pso_) return;
    pool_for_draw(cmd, true);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // Root parameter 1 is the terrain root's SRV at t0, where the rocks put
    // their instance range and the mushrooms theirs.
    cmd->SetGraphicsRootShaderResourceView(1, pool_->GetGPUVirtualAddress());
    cmd->SetPipelineState(draw_pso_.Get());
    cmd->DrawInstanced(6, pool_size_, 0, 0);
    pool_for_draw(cmd, false);
}

// THE ADDITIVE PASS GOES LAST, after every opaque thing in the scene, and
// that is the whole reason sparks could not be seen.
//
// It is blended and writes no depth -- a glow must not occlude what is
// behind it -- so it leaves the depth buffer holding whatever was there
// BEFORE it, which near the camera is the distant ground. Drawn where the
// cutout pass is, among the opaque geometry, every pass that followed
// (forage, the character, the trees and their prepass, the ground cover)
// then passed its own depth test against that untouched depth and painted
// straight over the sparks. In the spawn wood -- canopy and grass over
// most of the frame -- that was all of them.
//
// The cutout pass does not care: it writes depth like any other opaque
// surface, which is why chips were visible all along and the fault read as
// "the additive pipeline is broken". It was not: `--gpu-profile` has the
// additive draw rasterising 100 primitives and running 1,171 pixel-shader
// invocations a frame while nothing reached the screen.
//
// Blended last is the ordinary rule, and the only thing this layer needs
// of the order: additive is commutative, so these still sort among
// THEMSELVES not at all (decision 13).
static_assert(sizeof(Particles::FlameCard) == 48, "flame_cards.hlsl's Card");

void Particles::record_draw_additive(ID3D12GraphicsCommandList* cmd) {
    if (!ready_ || !draw_add_pso_ || !draw_additive_) return;
    pool_for_draw(cmd, true);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->SetGraphicsRootShaderResourceView(1, pool_->GetGPUVirtualAddress());
    cmd->SetPipelineState(draw_add_pso_.Get());
    cmd->DrawInstanced(6, pool_size_, 0, 0);
    pool_for_draw(cmd, false);
    // The flame cards, in the same blend. Each frame writes the other of
    // the two buffers, so the one the frame before is still reading is left
    // alone (an upload heap the GPU reads when the frame RUNS needs one per
    // frame in flight: CLAUDE.md).
    if (cards_pso_ && !cards_.empty()) {
        cards_ring_ = (cards_ring_ + 1) % kFrames;
        const UINT n = UINT((std::min)(cards_.size(), size_t(kMaxFlameCards)));
        std::memcpy(cards_cpu_[cards_ring_], cards_.data(), size_t(n) * sizeof(FlameCard));
        cmd->SetGraphicsRootShaderResourceView(1, cards_up_[cards_ring_]->GetGPUVirtualAddress());
        cmd->SetPipelineState(cards_pso_.Get());
        cmd->DrawInstanced(6, n, 0, 0);
    }
}

namespace {
// Must match cbuffer TransConstants in particles_trans.hlsl: 256 bytes.
struct TransConstants {
    float view_proj[16];
    float cam_pos[3];      float near_plane;
    float cam_fwd[3];      float far_plane;
    float inv_size[2];     float cam_alt_km;    float fog_on;
    float sky_sun_dir[3];  float fog_near;
    float sky_moon_dir[3]; float fog_log_ratio;
    float sun_disk[3];     float cam_sky;
    float moon_disk[3];    float soft_m;
    float hfog[3][4];
    float pool_size;       float debug;         float haze_on;   float max_sorted;
    // The frame's LIGHT (phase 3): where the key light is, what it puts out,
    // and the sky's mean. Six-way needs a direction to blend by and an
    // intensity to multiply, and phase 1's flat stand-in needed neither.
    float key_dir[3];      float sixway_on;
    float key_lux[3];      float key_open;
    float sky_mean[3];     float emit_n;
    float pad3[4];
    // THE FIRE UNDER THE PLUME (decision 5): xyz and range, then candela.
    // Four, as particles_trans.hlsl's kTransEmitters.
    float emit_pos[kTransEmitters][4];
    float emit_lux[kTransEmitters][4];
};
static_assert(sizeof(TransConstants) == 304 + kTransEmitters * 32,
              "TransConstants must match particles_trans.hlsl");

// How far behind a surface an element has faded out entirely. It is the one
// number the soft intersection has, and it wants to be about the size of the
// things it serves: much smaller and the fade is a hard edge again, much
// bigger and an element lying along the ground never reaches full strength.
const float kTransSoft = 0.5f;
const char* kTransShader = "engine/particles/shaders/particles_trans.hlsl";
const char* kSprayShader = "engine/particles/shaders/particles_spray.hlsl";
const char* kSortShader = "engine/particles/shaders/particles_trans_sort.hlsl";
// Matches cbuffer SortConstants in particles_trans_sort.hlsl, as ROOT
// CONSTANTS: eight DWORDs is cheaper than a CBV and there is nothing else
// in this root signature competing for the budget.
struct SortConstants {
    float cam_pos[3];  float pool_size;
    float cam_fwd[3];  float max_sorted;
    float key_dir[3];  float group_sigma;
};
static_assert(sizeof(SortConstants) == 48, "SortConstants must match particles_trans_sort.hlsl");
// How thick an element is to the light, per unit of its own opacity. A ray
// through the middle of a full-opacity ball costs twice this, so 0.9 leaves
// it about a sixth of the light -- a plume's core goes dark and its fringe
// does not.
const float kGroupSigma = 0.9f;
}  // namespace

// THE TRANSLUCENT PASS (docs/adr-013 phase 1), which is a pass and not a
// pipeline on the terrain's root: it draws after cs_composite, onto the lit
// scene, with the post chain's textures bound and no DSV at all.
bool Particles::init_translucent(DXGI_FORMAT target, const UINT heap_slots[7], std::string& error) {
    if (!device_) { error = "particles: init_translucent before init"; return false; }
    for (UINT f = 0; f < kFrames; ++f) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = sizeof(TransConstants);
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                                                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                    IID_PPV_ARGS(&trans_cb_[f])))) {
            error = "particles: translucent constants";
            return false;
        }
        trans_cb_[f]->Map(0, nullptr, &trans_cb_cpu_[f]);
    }
    {
        // b0 the constants, t0 the pool as a ROOT SRV (as the two scene
        // passes have it), and ONE TABLE for the post chain's textures at
        // their own slots in the renderer's heap. Those are the sea's own
        // descriptors, so nothing is created here and nothing new is bound.
        // t5 is the sort list, a ROOT SRV, so the table's registers are
        // not contiguous: t1..t4 the post chain's, then t6 and t7 the
        // six-way bake's two cards (phase 3).
        // ... and t9 the spray cards (spray_cards.h).
        static const UINT kReg[7] = {1, 2, 3, 4, 6, 7, 9};
        D3D12_DESCRIPTOR_RANGE r[7] = {};
        for (UINT k = 0; k < 7; ++k) {
            r[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            r[k].NumDescriptors = 1;
            r[k].BaseShaderRegister = kReg[k];
            r[k].OffsetInDescriptorsFromTableStart = heap_slots[k];
        }
        D3D12_ROOT_PARAMETER p[5] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[1].Descriptor.ShaderRegister = 0;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[2].DescriptorTable.NumDescriptorRanges = 7;
        p[2].DescriptorTable.pDescriptorRanges = r;
        // haze.hlsli's three samplers, as water.hlsl declares them. The
        // third WRAPS IN U because the sky-view table wraps in azimuth.
        D3D12_STATIC_SAMPLER_DESC ss[3] = {};
        ss[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        ss[1].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        ss[2].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        for (int k = 0; k < 3; ++k) {
            ss[k].AddressU = ss[k].AddressV = ss[k].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            ss[k].MaxLOD = D3D12_FLOAT32_MAX;
            ss[k].ShaderRegister = UINT(k);
            ss[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        }
        ss[2].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        // ...and the SORTED LIST (phase 2) as a second root SRV: the
        // draw walks it, not the pool.
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[3].Descriptor.ShaderRegister = 5;
        // ...and phase 4's group shadows at t8, parallel to the list.
        p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[4].Descriptor.ShaderRegister = 8;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 5;
        rsd.pParameters = p;
        rsd.NumStaticSamplers = 3;
        rsd.pStaticSamplers = ss;
        ComPtr<ID3DBlob> sig, serr;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &serr)) ||
            FAILED(device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                IID_PPV_ARGS(&trans_root_)))) {
            error = "particles: translucent root signature";
            if (serr) { error += ": "; error += static_cast<const char*>(serr->GetBufferPointer()); }
            return false;
        }
    }
    // --- the SORT (docs/adr-013 phase 2) -----------------------------------
    // The list: [0] the count, then kTransSortN entries of (pool index, key).
    {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = UINT64(kTransSortN + 1) * 8;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        // ALLOW_UNORDERED_ACCESS, and the whole of M1's world upload is the
        // reason this line is worth looking at twice: a buffer bound
        // through a root UAV without it showed up as DEVICE_HUNG with no
        // debug layer to say so.
        bd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                                                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                    IID_PPV_ARGS(&trans_list_)))) {
            error = "particles: translucent sort list";
            return false;
        }
        name_object(trans_list_.Get(), "translucent sort list");
        // Phase 4's shadows, one float an entry, parallel to the list.
        D3D12_RESOURCE_DESC sdw = bd;
        sdw.Width = UINT64(kTransSortN) * 4;
        if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &sdw,
                                                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                    IID_PPV_ARGS(&trans_shadow_)))) {
            error = "particles: translucent group shadows";
            return false;
        }
        name_object(trans_shadow_.Get(), "translucent group shadows");
        D3D12_HEAP_PROPERTIES rh = {};
        rh.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd = bd;
        rd.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (FAILED(device_->CreateCommittedResource(&rh, D3D12_HEAP_FLAG_NONE, &rd,
                                                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                    IID_PPV_ARGS(&trans_list_rb_)))) {
            error = "particles: translucent sort readback";
            return false;
        }
        D3D12_RESOURCE_DESC rdw = rd;
        rdw.Width = UINT64(kTransSortN) * 4;
        if (FAILED(device_->CreateCommittedResource(&rh, D3D12_HEAP_FLAG_NONE, &rdw,
                                                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                    IID_PPV_ARGS(&trans_shadow_rb_)))) {
            error = "particles: translucent shadow readback";
            return false;
        }
        // b0 root constants, t0 the pool, u0 the list. Nothing else.
        D3D12_ROOT_PARAMETER p[4] = {};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[0].Constants.Num32BitValues = sizeof(SortConstants) / 4;
        p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[1].Descriptor.ShaderRegister = 0;
        p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        p[2].Descriptor.ShaderRegister = 0;
        p[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;   // phase 4's shadows
        p[3].Descriptor.ShaderRegister = 1;
        p[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 4;
        rsd.pParameters = p;
        ComPtr<ID3DBlob> sig, serr;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &serr)) ||
            FAILED(device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                IID_PPV_ARGS(&sort_root_)))) {
            error = "particles: translucent sort root signature";
            if (serr) { error += ": "; error += static_cast<const char*>(serr->GetBufferPointer()); }
            return false;
        }
        const char* entry[4] = {"cs_trans_clear", "cs_trans_gather", "cs_trans_sort",
                                "cs_trans_shadow"};
        ComPtr<ID3D12PipelineState>* out[4] = {&clear_pso_, &gather_pso_, &sort_pso_,
                                               &shadow_pso_};
        for (int k = 0; k < 4; ++k) {
            ComPtr<ID3DBlob> cs;
            if (!compile_shader(kSortShader, entry[k], "cs_5_1", cs, error)) return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
            cd.pRootSignature = sort_root_.Get();
            cd.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
            if (FAILED(device_->CreateComputePipelineState(&cd, IID_PPV_ARGS(out[k]->GetAddressOf())))) {
                error = std::string("particles: ") + entry[k] + " pso";
                return false;
            }
        }
    }

    ComPtr<ID3DBlob> vs, ps;
    if (!compile_shader(kTransShader, "vs_trans", "vs_5_1", vs, error) ||
        !compile_shader(kTransShader, "ps_trans", "ps_5_1", ps, error))
        return false;
    // A FRESH desc with every field set here, never the cutout one mutated:
    // "the same as that one except" is exactly the shape of bug that cost
    // the additive pass a day (record_draw_additive says the rest).
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = trans_root_.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.BlendState.AlphaToCoverageEnable = FALSE;
    pd.BlendState.IndependentBlendEnable = FALSE;
    D3D12_RENDER_TARGET_BLEND_DESC& b = pd.BlendState.RenderTarget[0];
    b.BlendEnable = TRUE;
    b.LogicOpEnable = FALSE;
    b.SrcBlend = D3D12_BLEND_SRC_ALPHA;
    b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    b.BlendOp = D3D12_BLEND_OP_ADD;
    // The scene's ALPHA is the post chain's debug mark (scene_flat writes a
    // negative one and ps_final passes that colour straight through), so
    // this leaves it alone, exactly as the rain does.
    b.SrcBlendAlpha = D3D12_BLEND_ZERO;
    b.DestBlendAlpha = D3D12_BLEND_ONE;
    b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b.LogicOp = D3D12_LOGIC_OP_NOOP;
    b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN |
                              D3D12_COLOR_WRITE_ENABLE_BLUE;
    // NO DEPTH STATE AT ALL: no DSV is bound and the test is done by hand
    // against the depth COPY, which the pixel shader is already reading for
    // the soft fade. One read does both.
    pd.DepthStencilState.DepthEnable = FALSE;
    pd.DepthStencilState.StencilEnable = FALSE;
    pd.DSVFormat = DXGI_FORMAT_UNKNOWN;
    pd.SampleMask = UINT_MAX;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = target;
    pd.SampleDesc.Count = 1;
    if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&trans_pso_)))) {
        error = "particles: translucent CreateGraphicsPipelineState failed";
        return false;
    }
    // THE SPRAY PASS: the same root and blend, its own shaders, and a second
    // target -- the scene's REACTIVE mask, blended MAX, as the glows do.
    ComPtr<ID3DBlob> svs, sps;
    if (!compile_shader(kSprayShader, "vs_spray", "vs_5_1", svs, error) ||
        !compile_shader(kSprayShader, "ps_spray", "ps_5_1", sps, error))
        return false;
    pd.VS = {svs->GetBufferPointer(), svs->GetBufferSize()};
    pd.PS = {sps->GetBufferPointer(), sps->GetBufferSize()};
    pd.BlendState.IndependentBlendEnable = TRUE;
    D3D12_RENDER_TARGET_BLEND_DESC& rb = pd.BlendState.RenderTarget[1];
    rb.BlendEnable = TRUE;
    rb.SrcBlend = rb.DestBlend = D3D12_BLEND_ONE;
    rb.BlendOp = D3D12_BLEND_OP_MAX;
    rb.SrcBlendAlpha = rb.DestBlendAlpha = D3D12_BLEND_ONE;
    rb.BlendOpAlpha = D3D12_BLEND_OP_MAX;
    rb.LogicOp = D3D12_LOGIC_OP_NOOP;
    rb.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.NumRenderTargets = 2;
    pd.RTVFormats[1] = scene_targets::kReactive;
    if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&spray_pso_)))) {
        error = "particles: spray CreateGraphicsPipelineState failed";
        return false;
    }
    return true;
}

// The frame's constants, which the translucent and the spray pass share.
void Particles::fill_trans_cb(UINT frame, const TransFrame& f) {
    TransConstants c = {};
    std::memcpy(c.view_proj, f.view_proj, sizeof c.view_proj);
    for (int k = 0; k < 3; ++k) {
        c.cam_pos[k] = f.cam_pos[k];
        c.cam_fwd[k] = f.cam_fwd[k];
        c.sky_sun_dir[k] = f.sky_sun_dir[k];
        c.sky_moon_dir[k] = f.sky_moon_dir[k];
        c.sun_disk[k] = f.sun_disk[k];
        c.moon_disk[k] = f.moon_disk[k];
    }
    c.near_plane = f.near_plane;
    c.far_plane = f.far_plane;
    c.inv_size[0] = 1.0f / float(f.width ? f.width : 1);
    c.inv_size[1] = 1.0f / float(f.height ? f.height : 1);
    c.cam_alt_km = f.cam_alt_km;
    c.cam_sky = f.cam_sky;
    c.fog_on = f.fog_on;
    c.fog_near = f.fog_near;
    c.fog_log_ratio = f.fog_log_ratio;
    std::memcpy(c.hfog, f.hfog, sizeof c.hfog);
    c.soft_m = kTransSoft;
    c.max_sorted = float(kTransSortN);
    for (int k = 0; k < 3; ++k) {
        c.key_dir[k] = f.key_dir[k];
        c.key_lux[k] = f.key_lux[k];
        c.sky_mean[k] = f.sky_mean[k];
    }
    c.key_open = f.key_open;
    c.emit_n = float(f.emitters < 0 ? 0 : (f.emitters > kTransEmitters ? kTransEmitters : f.emitters));
    std::memcpy(c.emit_pos, f.emit_pos, sizeof c.emit_pos);
    std::memcpy(c.emit_lux, f.emit_lux, sizeof c.emit_lux);
    c.sixway_on = f.sixway ? 1.0f : 0.0f;
    c.pool_size = float(pool_size_);
    c.debug = trans_debug_ ? 1.0f : 0.0f;
    c.haze_on = trans_haze_ ? 1.0f : 0.0f;
    std::memcpy(trans_cb_cpu_[frame % kFrames], &c, sizeof c);
}

void Particles::record_draw_spray(ID3D12GraphicsCommandList* cmd, UINT frame, const TransFrame& f,
                                  const D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2],
                                  D3D12_GPU_DESCRIPTOR_HANDLE table) {
    if (!ready_ || !any_spray()) return;
    fill_trans_cb(frame, f);
    pool_for_draw(cmd, true);
    D3D12_VIEWPORT vp = {};
    vp.Width = float(f.width);
    vp.Height = float(f.height);
    vp.MaxDepth = 1.0f;
    D3D12_RECT sc = {0, 0, LONG(f.width), LONG(f.height)};
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sc);
    cmd->OMSetRenderTargets(2, rtvs, FALSE, nullptr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->SetGraphicsRootSignature(trans_root_.Get());
    cmd->SetGraphicsRootConstantBufferView(0, trans_cb_[frame % kFrames]->GetGPUVirtualAddress());
    cmd->SetGraphicsRootDescriptorTable(2, table);
    cmd->SetPipelineState(spray_pso_.Get());
    // ONLY THE SPRAY KINDS' OWN SLICES, by moving the root SRV to each one's
    // first slot: a kind's slice is contiguous, and walking the whole pool
    // for these few hundred cost more than drawing them.
    for (size_t k = 0; k < table_.kinds.size(); ++k) {
        if (table_.kinds[k].draw != particles::Draw::Spray) continue;
        cmd->SetGraphicsRootShaderResourceView(
            1, pool_->GetGPUVirtualAddress() + UINT64(begin_[k]) * sizeof(Readback));
        cmd->DrawInstanced(6, UINT(table_.kinds[k].budget), 0, 0);
    }
    pool_for_draw(cmd, false);
}

void Particles::record_draw_translucent(ID3D12GraphicsCommandList* cmd, UINT frame,
                                        const TransFrame& f, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                                        D3D12_GPU_DESCRIPTOR_HANDLE table) {
    if (!ready_ || !trans_pso_ || !draw_translucent_) return;
    fill_trans_cb(frame, f);

    pool_for_draw(cmd, true);

    // --- SORT, BACK TO FRONT (docs/adr-013 phase 2) ------------------------
    // Three dispatches, all tiny: zero the count, gather the live
    // translucent elements with their view depth, bitonic sort them in one
    // workgroup. `over` is not commutative, and the wrong order CHANGES AS
    // THE CAMERA MOVES, which reads as flicker rather than as a mistake.
    //
    // The gather is also what takes the draw down from the whole ring
    // (22,600 instances of which a few dozen are live) to the cap, so this
    // is cheaper than phase 1 was.
    {
        cmd->SetComputeRootSignature(sort_root_.Get());
        SortConstants sc = {};
        for (int k = 0; k < 3; ++k) {
            sc.cam_pos[k] = f.cam_pos[k];
            sc.cam_fwd[k] = f.cam_fwd[k];
        }
        sc.pool_size = float(pool_size_);
        sc.max_sorted = float(kTransSortN);
        for (int k = 0; k < 3; ++k) sc.key_dir[k] = f.key_dir[k];
        // Zero extinction is the A/B: every element then keeps all of the
        // key light, which is exactly what phase 3 shipped.
        sc.group_sigma = trans_group_ ? kGroupSigma : 0.0f;
        cmd->SetComputeRoot32BitConstants(0, sizeof(SortConstants) / 4, &sc, 0);
        cmd->SetComputeRootShaderResourceView(1, pool_->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(2, trans_list_->GetGPUVirtualAddress());
        cmd->SetComputeRootUnorderedAccessView(3, trans_shadow_->GetGPUVirtualAddress());
        D3D12_RESOURCE_BARRIER uav = {};
        uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav.UAV.pResource = trans_list_.Get();
        cmd->SetPipelineState(clear_pso_.Get());
        cmd->Dispatch(1, 1, 1);
        cmd->ResourceBarrier(1, &uav);
        cmd->SetPipelineState(gather_pso_.Get());
        cmd->Dispatch((pool_size_ + 63u) / 64u, 1, 1);
        cmd->ResourceBarrier(1, &uav);
        // --no-translucent-sort leaves the list in the POOL'S OWN ORDER,
        // which is the mutation every sorting check is measured against.
        if (trans_sort_) {
            cmd->SetPipelineState(sort_pso_.Get());
            cmd->Dispatch(1, 1, 1);
            cmd->ResourceBarrier(1, &uav);
        }
        // PHASE 4: what each element keeps of the key light once the others
        // have taken their share. After the sort, so the shadows come out
        // parallel to the list the draw walks.
        //
        // ALWAYS DISPATCHED, with the A/B on the EXTINCTION rather than on
        // the dispatch. Skipping it left the buffer unwritten -- zeros --
        // so --no-group-shadow multiplied every element by nothing and the
        // layer went black. A switch that is meant to remove a term has to
        // leave the identity behind, not an empty buffer.
        {
            cmd->SetPipelineState(shadow_pso_.Get());
            cmd->Dispatch((UINT(kTransSortN) + 63u) / 64u, 1, 1);
            D3D12_RESOURCE_BARRIER su = {};
            su.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            su.UAV.pResource = trans_shadow_.Get();
            cmd->ResourceBarrier(1, &su);
        }
        // The guard's copy, when it asked for one. Between the sort and the
        // draw, so what comes back is exactly what was drawn.
        if (trans_rb_) {
            D3D12_RESOURCE_BARRIER cs = {};
            cs.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            cs.Transition.pResource = trans_list_.Get();
            cs.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            cs.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cs.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmd->ResourceBarrier(1, &cs);
            cmd->CopyResource(trans_list_rb_.Get(), trans_list_.Get());
            std::swap(cs.Transition.StateBefore, cs.Transition.StateAfter);
            cmd->ResourceBarrier(1, &cs);
            D3D12_RESOURCE_BARRIER cw = cs;
            cw.Transition.pResource = trans_shadow_.Get();
            cw.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            cw.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cmd->ResourceBarrier(1, &cw);
            cmd->CopyResource(trans_shadow_rb_.Get(), trans_shadow_.Get());
            std::swap(cw.Transition.StateBefore, cw.Transition.StateAfter);
            cmd->ResourceBarrier(1, &cw);
        }
        D3D12_RESOURCE_BARRIER tr = {};
        tr.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        tr.Transition.pResource = trans_list_.Get();
        tr.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        tr.Transition.StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                   D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        tr.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cmd->ResourceBarrier(1, &tr);
    }

    D3D12_VIEWPORT vp = {};
    vp.Width = float(f.width);
    vp.Height = float(f.height);
    vp.MaxDepth = 1.0f;
    D3D12_RECT sc = {0, 0, LONG(f.width), LONG(f.height)};
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sc);
    cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->SetGraphicsRootSignature(trans_root_.Get());
    cmd->SetGraphicsRootConstantBufferView(0, trans_cb_[frame % kFrames]->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(1, pool_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootDescriptorTable(2, table);
    cmd->SetGraphicsRootShaderResourceView(3, trans_list_->GetGPUVirtualAddress());
    cmd->SetGraphicsRootShaderResourceView(4, trans_shadow_->GetGPUVirtualAddress());
    cmd->SetPipelineState(trans_pso_.Get());
    // THE CAP'S WORTH, not the pool's: the vertex shader reads the list's
    // own count and collapses the rest, so no ExecuteIndirect and nothing
    // read back. 2,048 instances where phase 1 asked for 22,600.
    cmd->DrawInstanced(6, UINT(kTransSortN), 0, 0);

    D3D12_RESOURCE_BARRIER back = {};
    back.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    back.Transition.pResource = trans_list_.Get();
    back.Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                  D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    back.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    back.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &back);
    pool_for_draw(cmd, false);
}

void Particles::record_readback(ID3D12GraphicsCommandList* cmd) {
    if (!ready_) return;
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = pool_.Get();
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmd->ResourceBarrier(1, &b);
    cmd->CopyResource(readback_.Get(), pool_.Get());
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    cmd->ResourceBarrier(1, &b);
}

// A group is ONE EMITTER. The alternative -- one light per kind -- is
// wrong the moment two fires throw the same row: the centroid of all the
// sparks in the world hangs in the air between them, lighting neither.
//
// Matching is by where the burst CAME FROM, not by where its particles
// have got to, because the emitter is the thing that persists: a shower
// drifts downwind and the next burst still belongs to the fire.
int Particles::pick_group(int kind, const float pos[3]) {
    const particles::ParticleKind& k = table_.kinds[size_t(kind)];
    const int first = first_group_[size_t(kind)];
    const int n = k.light.max_lights;
    int best = -1, freed = -1, dimmest = 0;
    float best_d2 = kGroupMerge * kGroupMerge, dim = 1e30f;
    for (int g = 0; g < n; ++g) {
        const GroupCpu& c = group_cpu_[size_t(first + g)];
        const float alive = last_groups_[size_t(first + g)].alive;
        // Free: nothing alight AND nothing emitted into it lately. The
        // live count is a frame or two old, so a group that has just taken
        // its first burst still reads empty and must not be handed away.
        if (!c.active || (alive <= 0.0f && frames_ - c.last > kGroupStale)) {
            if (freed < 0) freed = g;
            continue;
        }
        const float dx = c.origin[0] - pos[0], dy = c.origin[1] - pos[1],
                    dz = c.origin[2] - pos[2];
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < best_d2) { best_d2 = d2; best = g; }
        if (alive < dim) { dim = alive; dimmest = g; }
    }
    // Near one, else a free one, else the DIMMEST -- the trample map's
    // rule in another coat: the budget is the order, and the group with
    // least alight is the one whose light will be missed least.
    const int g = best >= 0 ? best : (freed >= 0 ? freed : dimmest);
    GroupCpu& c = group_cpu_[size_t(first + g)];
    for (int i = 0; i < 3; ++i) c.origin[i] = pos[i];
    c.last = frames_;
    c.active = true;
    return g;
}

void Particles::read_groups(UINT frame) {
    if (!ready_ || !group_count_) return;
    const UINT slot = frame % kFrames;
    if (!groups_pending_[slot]) return;
    void* p = nullptr;
    const D3D12_RANGE whole = {0, size_t(group_count_) * sizeof(GroupLight)};
    if (FAILED(groups_rb_[slot]->Map(0, &whole, &p))) return;
    std::memcpy(last_groups_.data(), p, size_t(group_count_) * sizeof(GroupLight));
    const D3D12_RANGE none = {0, 0};
    groups_rb_[slot]->Unmap(0, &none);
}

void Particles::lights(std::vector<LocalLight>& out) const {
    if (!ready_ || !group_count_) return;
    for (size_t i = 0; i < table_.kinds.size(); ++i) {
        const particles::ParticleKind& k = table_.kinds[i];
        if (k.light.mode == particles::LightMode::None) continue;
        const int first = first_group_[i];
        for (int g = 0; g < k.light.max_lights; ++g) {
            const GroupLight& gl = last_groups_[size_t(first + g)];
            if (gl.alive < 1.0f) continue;
            float lm = k.light.lumens * gl.alive;
            if (lm > k.light.lumens_max) lm = k.light.lumens_max;
            // Under a lumen is not a light, it is arithmetic: a slot of
            // the 256 for something nobody can see is the one cost
            // decision 7 asks this layer not to impose.
            if (lm < 1.0f) continue;
            LocalLight l;
            for (int c = 0; c < 3; ++c) l.pos[c] = gl.centre[c];
            l.lumens = lm;
            l.range = k.light.range_m;
            l.shadow = k.light.shadow;
            // NOT a flame. `flicker` is the engine's own word for one, and
            // main.cpp's spark_frame throws sparks off every light that
            // claims to be a flame -- so a spark group calling itself one
            // would throw sparks off itself, for ever.
            l.flicker = 0.0f;
            // The light's COLOUR, not its power: the kind's own colour at
            // a luminance of 1, which is what LocalLight::color means.
            const float lum = 0.2126f * k.colour[0] + 0.7152f * k.colour[1] +
                              0.0722f * k.colour[2];
            if (lum > 1e-4f)
                for (int c = 0; c < 3; ++c) l.color[c] = k.colour[c] / lum;
            // Stable per (kind, group), so a group keeps whatever the
            // renderer gives a light that stays: a shadow slot, its cached
            // faces, the near field's fast-light memory. The high bit
            // marks the mushrooms' ids; this one marks these.
            l.id = 0x40000000u | (unsigned(i) << 8) | unsigned(g);
            out.push_back(l);
        }
    }
}

bool Particles::read_translucent_list(std::vector<SortEntry>& out, unsigned& counted) {
    out.clear();
    counted = 0;
    if (!trans_list_rb_ || !trans_rb_) return false;
    void* p = nullptr;
    D3D12_RANGE whole = {0, size_t(kTransSortN + 1) * 8};
    if (FAILED(trans_list_rb_->Map(0, &whole, &p))) return false;
    const unsigned* u = static_cast<const unsigned*>(p);
    counted = u[0];   // how many there WERE, which can exceed the cap
    const unsigned n = counted < unsigned(kTransSortN) ? counted : unsigned(kTransSortN);
    out.resize(n);
    for (unsigned i = 0; i < n; ++i) {
        SortEntry e;
        e.index = u[2 + i * 2];
        std::memcpy(&e.key, &u[3 + i * 2], sizeof e.key);
        out[i] = e;
    }
    D3D12_RANGE none = {0, 0};
    trans_list_rb_->Unmap(0, &none);
    return true;
}

bool Particles::read_translucent_shadow(std::vector<float>& out) {
    out.clear();
    if (!trans_shadow_rb_ || !trans_rb_) return false;
    void* p = nullptr;
    D3D12_RANGE whole = {0, size_t(kTransSortN) * 4};
    if (FAILED(trans_shadow_rb_->Map(0, &whole, &p))) return false;
    out.assign(static_cast<const float*>(p), static_cast<const float*>(p) + kTransSortN);
    D3D12_RANGE none = {0, 0};
    trans_shadow_rb_->Unmap(0, &none);
    return true;
}

const Particles::Readback* Particles::map_readback() {
    if (!ready_) return nullptr;
    void* p = nullptr;
    D3D12_RANGE whole = {0, size_t(pool_size_) * sizeof(Readback)};
    if (FAILED(readback_->Map(0, &whole, &p))) return nullptr;
    return static_cast<const Readback*>(p);
}

}  // namespace engine


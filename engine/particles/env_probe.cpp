// ---------------------------------------------------------------------------
// `engine.exe --env-probe` (ADR-008 phase 1): does the particle substrate
// mean the same thing to both compilers?
//
// `environment.h` is compiled as C++ and as HLSL. This runs its shared
// functions on both sides over the same table of cases and compares, the
// way --probe-field compares the field function: a TOLERANCE comparison,
// never a hash (invariant 8 -- shader languages may reassociate and fuse,
// so an exact check against a GPU is impossible whichever backend ships).
//
// WHAT IT COVERS. Everything in environment.h that turns raw samples into
// an answer: the occupancy ramp, depth under the top surface, how cover
// fades in, how daylight dies down a tunnel, the sheltered wind, and the
// escape gradient -- which gets its own dispatch because it is an
// out-parameter function, the exact shape that broke silently in
// water_wave.h and did not look broken.
//
// WHAT IT DOES NOT COVER, deliberately. Sampling: the GPU loads the near
// field's textures and the CPU evaluates the field, and no header can
// share that (environment.h says why). Density parity between the two is
// already --probe-field's job. The rest arrives when phase 2 gives the
// sampler a caller.
//
// It needs no window, no world and no renderer -- the raw values arrive in
// the case, so every branch is reached exactly rather than hunted for in a
// real world. It does need a device, since running the HLSL is the point.
// ---------------------------------------------------------------------------
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "engine/particles/environment.h"
#include "engine/render/shader_compile.h"

namespace engine {
namespace {

// ComPtr is `engine`'s already (shader_compile.h brings Microsoft::WRL's in).
// A second alias here is not a redefinition but an AMBIGUITY, since both are
// visible from inside namespace engine.

// Must match EnvCase in env_probe.hlsl, field for field.
struct PtEnvCase {
    float wind_dir[2], drift[2];
    float wind_speed, gust, time, sky_inv_l;
    float cover_from, cover_to, pad0, pad1;
    float density, top, sky_dist, known;
    float px, py, pz, pad2;
};
struct PtEnvOut {
    float wind[3], cover;
    float occupancy, sky_access, depth, known;
};
struct PtEscCase {
    float neg[4];   // dx_neg, dy_neg, dz_neg, here
    float pos[4];   // dx_pos, dy_pos, dz_pos, pad
};
struct PtEscOut {
    float dir[3], found;
};

static_assert(sizeof(PtEnvCase) == 80, "EnvCase layout must match the shader");
static_assert(sizeof(PtEnvOut) == 32, "EnvOut layout must match the shader");
static_assert(sizeof(PtEscCase) == 32, "EscCase layout must match the shader");
static_assert(sizeof(PtEscOut) == 16, "EscOut layout must match the shader");

PtEnvCase make_case(const char* /*name*/, float density, float top, float sky,
                    float known, float y, float wind_speed, float gust,
                    float drift_x, float time) {
    PtEnvCase c = {};
    c.wind_dir[0] = 0.6f; c.wind_dir[1] = 0.8f;   // a unit heading off the axes
    c.drift[0] = drift_x; c.drift[1] = drift_x * 0.5f;
    c.wind_speed = wind_speed;
    c.gust = gust;
    c.time = time;
    c.sky_inv_l = 1.0f / 12.0f;
    c.cover_from = 0.5f;
    c.cover_to = 1.5f;
    c.density = density;
    c.top = top;
    c.sky_dist = sky;
    c.known = known;
    c.px = 137.25f; c.py = y; c.pz = -488.5f;
    return c;
}

struct Case { const char* name; PtEnvCase c; };

std::vector<Case> build_cases() {
    std::vector<Case> v;
    const float kTop = 10.0f;
    // name, density, top, sky_dist, known, y, wind, gust, drift, time
    v.push_back({"open air, still",        make_case("", -5.0f, kTop, 0.0f, 1.0f, 20.0f, 0.0f, 0.0f, 0.0f, 0.0f)});
    v.push_back({"open air, 6 m/s",        make_case("", -5.0f, kTop, 0.0f, 1.0f, 20.0f, 6.0f, 0.5f, 0.0f, 0.0f)});
    v.push_back({"open air, gusting",      make_case("", -5.0f, kTop, 0.0f, 1.0f, 20.0f, 9.0f, 1.0f, 81.5f, 37.25f)});
    v.push_back({"at the cover threshold", make_case("", -1.0f, kTop, 0.0f, 1.0f, kTop - 0.5f, 6.0f, 0.5f, 0.0f, 0.0f)});
    v.push_back({"half covered",           make_case("", -1.0f, kTop, 2.0f, 1.0f, kTop - 1.0f, 6.0f, 0.5f, 0.0f, 0.0f)});
    v.push_back({"fully covered",          make_case("", -1.0f, kTop, 6.0f, 1.0f, kTop - 1.5f, 6.0f, 0.5f, 0.0f, 0.0f)});
    v.push_back({"a tunnel, 20 m of path", make_case("", -2.0f, kTop, 20.0f, 1.0f, kTop - 3.0f, 6.0f, 0.5f, 0.0f, 0.0f)});
    v.push_back({"sealed air",             make_case("", -2.0f, kTop, 255.0f, 1.0f, kTop - 8.0f, 6.0f, 0.5f, 0.0f, 0.0f)});
    v.push_back({"just inside the reach",  make_case("", -2.0f, kTop, 254.0f, 1.0f, kTop - 9.0f, 6.0f, 0.5f, 0.0f, 0.0f)});
    v.push_back({"beyond the volume",      make_case("", 0.0f, 0.0f, 255.0f, 0.0f, 20.0f, 6.0f, 0.5f, 0.0f, 0.0f)});
    v.push_back({"exactly at the surface", make_case("", 0.0f, kTop, 0.0f, 1.0f, kTop, 3.0f, 0.2f, 0.0f, 0.0f)});
    v.push_back({"shallow rock",           make_case("", 0.3f, kTop, 255.0f, 1.0f, kTop - 0.3f, 3.0f, 0.2f, 0.0f, 0.0f)});
    v.push_back({"deep rock",              make_case("", 2.0f, kTop, 255.0f, 1.0f, kTop - 2.0f, 3.0f, 0.2f, 0.0f, 0.0f)});
    v.push_back({"air just off a wall",    make_case("", -0.2f, kTop, 4.0f, 1.0f, kTop - 2.0f, 3.0f, 0.2f, 0.0f, 0.0f)});
    v.push_back({"sky right overhead",     make_case("", -3.0f, kTop, 0.0f, 1.0f, kTop - 4.0f, 12.0f, 0.8f, 410.0f, 99.5f)});
    v.push_back({"high above the ground",  make_case("", -40.0f, kTop, 0.0f, 1.0f, 60.0f, 20.0f, 1.0f, 1234.5f, 500.0f)});
    return v;
}

struct Esc { const char* name; PtEscCase c; };

std::vector<Esc> build_esc() {
    std::vector<Esc> v;
    auto mk = [](float xn, float xp, float yn, float yp, float zn, float zp, float here) {
        PtEscCase c = {};
        c.neg[0] = xn; c.neg[1] = yn; c.neg[2] = zn; c.neg[3] = here;
        c.pos[0] = xp; c.pos[1] = yp; c.pos[2] = zp; c.pos[3] = 0.0f;
        return c;
    };
    const float N = PT_NO_SKY;
    v.push_back({"flat, no way down",   mk(10, 10, 10, 10, 10, 10, 10)});
    v.push_back({"+x is nearer",        mk(12,  8, 12, 12, 12, 12, 10)});
    v.push_back({"-x is nearer",        mk( 8, 12, 12, 12, 12, 12, 10)});
    v.push_back({"up is nearer",        mk(12, 12, 12,  8, 12, 12, 10)});
    v.push_back({"walled in",           mk( N,  N,  N,  N,  N,  N, 10)});
    v.push_back({"nowhere from here",   mk( 8,  8,  8,  8,  8,  8,  N)});
    v.push_back({"+x and +y alike",     mk(12,  8, 12,  8, 12, 12, 10)});
    v.push_back({"one side is a wall",  mk( N,  6, 12, 12, 12, 12, 10)});
    return v;
}

bool near_enough(float a, float b, float tol) {
    const float d = a > b ? a - b : b - a;
    if (d <= tol) return true;
    const float m = (a < 0 ? -a : a) > (b < 0 ? -b : b) ? (a < 0 ? -a : a) : (b < 0 ? -b : b);
    return d <= tol * m;
}

// --- a bare compute device --------------------------------------------------
struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> cmd;
    ComPtr<ID3D12Fence> fence;
    HANDLE event = nullptr;
    UINT64 fence_value = 0;

    bool init(std::string& error) {
        ComPtr<IDXGIFactory4> factory;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
            error = "CreateDXGIFactory2 failed";
            return false;
        }
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d = {};
            adapter->GetDesc1(&d);
            if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                            IID_PPV_ARGS(&device)))) break;
            device.Reset();
        }
        if (!device) { error = "no D3D12 device"; return false; }
        D3D12_COMMAND_QUEUE_DESC qd = {};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)))) {
            error = "CreateCommandQueue failed"; return false;
        }
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                  IID_PPV_ARGS(&alloc))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             alloc.Get(), nullptr, IID_PPV_ARGS(&cmd)))) {
            error = "command list creation failed"; return false;
        }
        cmd->Close();
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
            error = "CreateFence failed"; return false;
        }
        event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        return event != nullptr;
    }

    void wait() {
        ++fence_value;
        queue->Signal(fence.Get(), fence_value);
        if (fence->GetCompletedValue() < fence_value) {
            fence->SetEventOnCompletion(fence_value, event);
            WaitForSingleObject(event, INFINITE);
        }
    }

    // A buffer. `uav` adds ALLOW_UNORDERED_ACCESS, which a buffer bound
    // through a ROOT UAV must have: root descriptors are not bounds checked
    // and this machine has no debug layer, so the whole of M1's world upload
    // missing that one flag showed up as DEVICE_HUNG (CLAUDE.md).
    bool buffer(ComPtr<ID3D12Resource>& out, size_t bytes, D3D12_HEAP_TYPE heap,
                bool uav, D3D12_RESOURCE_STATES state) {
        D3D12_HEAP_PROPERTIES hp = {};
        hp.Type = heap;
        D3D12_RESOURCE_DESC rd = {};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = bytes < 256 ? 256 : bytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = uav ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
                       : D3D12_RESOURCE_FLAG_NONE;
        return SUCCEEDED(device->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &rd, state, nullptr, IID_PPV_ARGS(&out)));
    }
};

template <class T>
bool upload(Gpu& g, ComPtr<ID3D12Resource>& out, const std::vector<T>& data) {
    if (!g.buffer(out, data.size() * sizeof(T), D3D12_HEAP_TYPE_UPLOAD, false,
                  D3D12_RESOURCE_STATE_GENERIC_READ))
        return false;
    void* p = nullptr;
    D3D12_RANGE none = {0, 0};
    if (FAILED(out->Map(0, &none, &p))) return false;
    std::memcpy(p, data.data(), data.size() * sizeof(T));
    out->Unmap(0, nullptr);
    return true;
}

}  // namespace

int run_env_probe(const char* path) {
    const std::vector<Case> cases = build_cases();
    const std::vector<Esc> escs = build_esc();

    FILE* f = std::fopen(path, "w");
    // A macro, not a variadic lambda: C-style varargs through a lambda's
    // captured state is not something to rely on, and this only ever writes
    // to one file.
#define REPORT(...) do { if (f) std::fprintf(f, __VA_ARGS__); } while (0)
    REPORT("--env-probe: the particle substrate, C++ against HLSL\n");
    REPORT("engine/particles/environment.h compiled both ways, the same cases\n");
    REPORT("through both, compared with a tolerance (invariant 8: never a hash).\n\n");

    // --- the CPU's answers, first: they cost nothing and a GPU that hangs
    // --- takes the process with it, so the numbers worth having go down now.
    std::vector<PtEnvOut> cpu(cases.size());
    for (size_t i = 0; i < cases.size(); ++i) {
        const PtEnvCase& c = cases[i].c;
        PtEnvParams prm = pt_env_defaults();
        prm.wind_dir.x = c.wind_dir[0]; prm.wind_dir.y = c.wind_dir[1];
        prm.drift.x = c.drift[0]; prm.drift.y = c.drift[1];
        prm.wind_speed = c.wind_speed;
        prm.gust = c.gust;
        prm.time = c.time;
        prm.sky_inv_l = c.sky_inv_l;
        prm.cover_from = c.cover_from;
        prm.cover_to = c.cover_to;
        PtEnvRaw raw;
        raw.density = c.density; raw.top = c.top;
        raw.sky_dist = c.sky_dist; raw.known = c.known;
        const PtEnv e = pt_env_resolve(prm, raw, c.px, c.py, c.pz);
        cpu[i].wind[0] = e.wind.x; cpu[i].wind[1] = e.wind.y; cpu[i].wind[2] = e.wind.z;
        cpu[i].cover = e.cover;
        cpu[i].occupancy = e.occupancy;
        cpu[i].sky_access = e.sky_access;
        cpu[i].depth = e.depth;
        cpu[i].known = e.known;
    }
    std::vector<PtEscOut> cpu_esc(escs.size());
    for (size_t i = 0; i < escs.size(); ++i) {
        const PtEscCase& c = escs[i].c;
        pt_float3 d;
        const bool found = pt_escape_dir(c.neg[0], c.pos[0], c.neg[1], c.pos[1],
                                         c.neg[2], c.pos[2], c.neg[3], d);
        cpu_esc[i].dir[0] = d.x; cpu_esc[i].dir[1] = d.y; cpu_esc[i].dir[2] = d.z;
        cpu_esc[i].found = found ? 1.0f : 0.0f;
    }

    Gpu g;
    std::string error;
    if (!g.init(error)) {
        REPORT("FAILED: %s\n", error.c_str());
        if (f) std::fclose(f);
        return 1;
    }

    // Always a real compile: a cache hit answers "did it compile last time",
    // which is not the question (--check-dialect's rule).
    shader_cache_enabled() = false;
    ComPtr<ID3DBlob> cs_env, cs_esc;
    if (!compile_shader("engine/particles/shaders/env_probe.hlsl", "cs_env_probe",
                        "cs_5_1", cs_env, error)) {
        REPORT("FAILED to compile environment.h as HLSL:\n\n%s\n", error.c_str());
        if (f) std::fclose(f);
        return 1;
    }
    if (!compile_shader("engine/particles/shaders/env_probe.hlsl", "cs_esc_probe",
                        "cs_5_1", cs_esc, error)) {
        REPORT("FAILED to compile the escape probe:\n\n%s\n", error.c_str());
        if (f) std::fclose(f);
        return 1;
    }
    REPORT("environment.h compiles as HLSL: OK (%zu + %zu bytes of bytecode)\n\n",
        size_t(cs_env->GetBufferSize()), size_t(cs_esc->GetBufferSize()));

    // Root signature: 32 bits of count, then two SRV/UAV pairs as ROOT
    // descriptors -- 1 + 8 of the 64 DWORDs, and no descriptor heap at all.
    D3D12_ROOT_PARAMETER rp[5] = {};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[0].Constants.Num32BitValues = 4;
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    rp[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    rp[3].Descriptor.ShaderRegister = 1;
    rp[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    rp[4].Descriptor.ShaderRegister = 1;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 5;
    rsd.pParameters = rp;
    ComPtr<ID3DBlob> rsb, rse;
    if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsb, &rse))) {
        REPORT("FAILED: D3D12SerializeRootSignature\n");
        if (f) std::fclose(f);
        return 1;
    }
    ComPtr<ID3D12RootSignature> root;
    if (FAILED(g.device->CreateRootSignature(0, rsb->GetBufferPointer(),
                                             rsb->GetBufferSize(), IID_PPV_ARGS(&root)))) {
        REPORT("FAILED: CreateRootSignature\n");
        if (f) std::fclose(f);
        return 1;
    }
    auto pso_for = [&](ID3DBlob* cs, ComPtr<ID3D12PipelineState>& p) {
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = root.Get();
        pd.CS.pShaderBytecode = cs->GetBufferPointer();
        pd.CS.BytecodeLength = cs->GetBufferSize();
        return SUCCEEDED(g.device->CreateComputePipelineState(&pd, IID_PPV_ARGS(&p)));
    };
    ComPtr<ID3D12PipelineState> pso_env, pso_esc;
    if (!pso_for(cs_env.Get(), pso_env) || !pso_for(cs_esc.Get(), pso_esc)) {
        REPORT("FAILED: CreateComputePipelineState\n");
        if (f) std::fclose(f);
        return 1;
    }

    std::vector<PtEnvCase> case_data;
    for (const Case& c : cases) case_data.push_back(c.c);
    std::vector<PtEscCase> esc_data;
    for (const Esc& e : escs) esc_data.push_back(e.c);

    ComPtr<ID3D12Resource> cases_buf, esc_buf, env_uav, esc_uav, env_rb, esc_rb;
    const size_t env_bytes = cases.size() * sizeof(PtEnvOut);
    const size_t esc_bytes = escs.size() * sizeof(PtEscOut);
    if (!upload(g, cases_buf, case_data) || !upload(g, esc_buf, esc_data) ||
        !g.buffer(env_uav, env_bytes, D3D12_HEAP_TYPE_DEFAULT, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) ||
        !g.buffer(esc_uav, esc_bytes, D3D12_HEAP_TYPE_DEFAULT, true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) ||
        !g.buffer(env_rb, env_bytes, D3D12_HEAP_TYPE_READBACK, false, D3D12_RESOURCE_STATE_COPY_DEST) ||
        !g.buffer(esc_rb, esc_bytes, D3D12_HEAP_TYPE_READBACK, false, D3D12_RESOURCE_STATE_COPY_DEST)) {
        REPORT("FAILED: buffer creation\n");
        if (f) std::fclose(f);
        return 1;
    }

    g.alloc->Reset();
    g.cmd->Reset(g.alloc.Get(), nullptr);
    g.cmd->SetComputeRootSignature(root.Get());
    const UINT counts[4] = {UINT(cases.size()), 0, 0, 0};
    g.cmd->SetComputeRoot32BitConstants(0, 4, counts, 0);
    g.cmd->SetComputeRootShaderResourceView(1, cases_buf->GetGPUVirtualAddress());
    g.cmd->SetComputeRootUnorderedAccessView(2, env_uav->GetGPUVirtualAddress());
    g.cmd->SetComputeRootShaderResourceView(3, esc_buf->GetGPUVirtualAddress());
    g.cmd->SetComputeRootUnorderedAccessView(4, esc_uav->GetGPUVirtualAddress());
    g.cmd->SetPipelineState(pso_env.Get());
    g.cmd->Dispatch(UINT((cases.size() + 63) / 64), 1, 1);
    const UINT esc_counts[4] = {UINT(escs.size()), 0, 0, 0};
    g.cmd->SetComputeRoot32BitConstants(0, 4, esc_counts, 0);
    g.cmd->SetPipelineState(pso_esc.Get());
    g.cmd->Dispatch(UINT((escs.size() + 63) / 64), 1, 1);
    D3D12_RESOURCE_BARRIER b[2] = {};
    for (int i = 0; i < 2; ++i) {
        b[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b[i].Transition.pResource = i == 0 ? env_uav.Get() : esc_uav.Get();
        b[i].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        b[i].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b[i].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    }
    g.cmd->ResourceBarrier(2, b);
    g.cmd->CopyResource(env_rb.Get(), env_uav.Get());
    g.cmd->CopyResource(esc_rb.Get(), esc_uav.Get());
    g.cmd->Close();
    ID3D12CommandList* lists[] = {g.cmd.Get()};
    g.queue->ExecuteCommandLists(1, lists);
    g.wait();

    const PtEnvOut* gpu = nullptr;
    const PtEscOut* gpu_esc = nullptr;
    D3D12_RANGE whole_env = {0, env_bytes};
    D3D12_RANGE whole_esc = {0, esc_bytes};
    if (FAILED(env_rb->Map(0, &whole_env, (void**)&gpu)) ||
        FAILED(esc_rb->Map(0, &whole_esc, (void**)&gpu_esc))) {
        REPORT("FAILED: could not map the readback (device removed 0x%08lx)\n",
            (unsigned long)g.device->GetDeviceRemovedReason());
        if (f) std::fclose(f);
        return 1;
    }

    // Two tolerances, because the two halves of this header are not equally
    // reproducible and pretending otherwise would mean either a test that
    // fails on float noise or one too slack to catch a real bug.
    //
    // Everything but the wind agrees to 1e-5 and in fact agrees EXACTLY:
    // saturate, smoothstep, a subtraction and an exp, all on small numbers.
    //
    // The wind does not, and cannot. `wind_gust_at` is value noise over a
    // hash that takes `frac` of large products, and frac of a large number
    // is catastrophic cancellation: the last bit of a product -- which HLSL
    // is free to fuse and reassociate (invariant 8) -- comes out of the frac
    // as a relative difference many orders larger, and the value-noise lerps
    // carry it. Measured worst 1.4e-4 relative, and it grows with the drift,
    // which is exactly what bigger products inside the frac predict.
    // 2e-3 leaves an order of margin over that while still catching anything
    // structural: the out-parameter trap, a wrong constant, a missing term.
    const float kTol = 1.0e-5f;
    const float kWindTol = 2.0e-3f;
    int failures = 0;
    double worst = 0.0;
    double worst_wind_rel = 0.0;
    const char* worst_at = "";
    const char* worst_field = "";

    REPORT("--- resolve: %zu cases, tolerance %.0e (wind %.0e: see below) ---\n\n",
           cases.size(), kTol, kWindTol);
    REPORT("%-24s %8s %6s %6s %6s %8s  %s\n",
        "case", "|wind|", "cover", "occ", "sky", "depth", "C++ vs HLSL");
    for (size_t i = 0; i < cases.size(); ++i) {
        const PtEnvOut& a = cpu[i];
        const PtEnvOut& b2 = gpu[i];
        struct Field { const char* name; float x, y; bool wind; };
        const Field fs[8] = {
            {"wind.x", a.wind[0], b2.wind[0], true}, {"wind.y", a.wind[1], b2.wind[1], true},
            {"wind.z", a.wind[2], b2.wind[2], true}, {"cover", a.cover, b2.cover, false},
            {"occupancy", a.occupancy, b2.occupancy, false},
            {"sky_access", a.sky_access, b2.sky_access, false},
            {"depth", a.depth, b2.depth, false}, {"known", a.known, b2.known, false}};
        bool ok = true;
        for (const Field& fd : fs) {
            const double d = fd.x > fd.y ? double(fd.x) - fd.y : double(fd.y) - fd.x;
            const double m = (fd.x < 0 ? -fd.x : fd.x) > (fd.y < 0 ? -fd.y : fd.y)
                                 ? double(fd.x < 0 ? -fd.x : fd.x) : double(fd.y < 0 ? -fd.y : fd.y);
            if (fd.wind) {
                const double rel = m > 0.0 ? d / m : 0.0;
                if (rel > worst_wind_rel) worst_wind_rel = rel;
            } else if (d > worst) {
                worst = d; worst_at = cases[i].name; worst_field = fd.name;
            }
            if (!near_enough(fd.x, fd.y, fd.wind ? kWindTol : kTol)) {
                ok = false;
                ++failures;
                REPORT("  MISMATCH %-16s %s: C++ %.9g, HLSL %.9g\n",
                    cases[i].name, fd.name, fd.x, fd.y);
            }
        }
        const float wl = pt_sqrt(a.wind[0] * a.wind[0] + a.wind[1] * a.wind[1] + a.wind[2] * a.wind[2]);
        REPORT("%-24s %8.3f %6.3f %6.3f %6.3f %8.3f  %s\n",
            cases[i].name, wl, a.cover, a.occupancy, a.sky_access, a.depth,
            ok ? "agree" : "DIFFER");
    }

    REPORT("\n--- the escape gradient: %zu cases (an out parameter, so its own pass) ---\n\n",
        escs.size());
    REPORT("%-22s %7s %7s %7s  %-6s %s\n", "case", "dir.x", "dir.y", "dir.z", "found", "C++ vs HLSL");
    for (size_t i = 0; i < escs.size(); ++i) {
        const PtEscOut& a = cpu_esc[i];
        const PtEscOut& b2 = gpu_esc[i];
        bool ok = true;
        const float av[4] = {a.dir[0], a.dir[1], a.dir[2], a.found};
        const float bv[4] = {b2.dir[0], b2.dir[1], b2.dir[2], b2.found};
        const char* nm[4] = {"dir.x", "dir.y", "dir.z", "found"};
        for (int k = 0; k < 4; ++k) {
            const double d = av[k] > bv[k] ? double(av[k]) - bv[k] : double(bv[k]) - av[k];
            if (d > worst) { worst = d; worst_at = escs[i].name; worst_field = nm[k]; }
            if (!near_enough(av[k], bv[k], kTol)) {
                ok = false;
                ++failures;
                REPORT("  MISMATCH %-16s %s: C++ %.9g, HLSL %.9g\n",
                    escs[i].name, nm[k], av[k], bv[k]);
            }
        }
        REPORT("%-22s %7.3f %7.3f %7.3f  %-6s %s\n", escs[i].name,
            a.dir[0], a.dir[1], a.dir[2], a.found > 0.5f ? "yes" : "no",
            ok ? "agree" : "DIFFER");
    }

    REPORT("\nworst disagreement away from the wind: %.3g (%s, %s), tolerance %.0e\n",
           worst, worst_at[0] ? worst_at : "nothing differed",
           worst_field[0] ? worst_field : "-", kTol);
    REPORT("worst wind disagreement: %.3g relative, tolerance %.0e\n"
           "  -- inherent, not a defect: the gust field hashes with frac() of\n"
           "  large products, where HLSL's freedom to fuse and reassociate\n"
           "  (invariant 8) comes out magnified. It grows with the drift, as\n"
           "  bigger products inside the frac predict. Everything else here\n"
           "  agrees exactly.\n",
           worst_wind_rel, kWindTol);
    REPORT("failures: %d\n", failures);
    REPORT("\nNot covered here, by design: SAMPLING. The GPU loads the near\n"
        "field's textures and the CPU evaluates the field; no header can\n"
        "share a texture fetch (environment.h says why). Density parity\n"
        "between the two is --probe-field's. The rest arrives with phase 2,\n"
        "when the sampler has a caller.\n");
    if (f) std::fclose(f);
    return failures;
}

}  // namespace engine

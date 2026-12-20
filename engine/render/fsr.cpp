#include "engine/render/fsr.h"

#include <d3d12.h>

// Without the SDK (tools/fsr/fetch_fsr.py not run) the engine still builds:
// every call answers "no FSR" and the renderer keeps its own TAA.
#if __has_include("third_party/ffx/upscalers/include/ffx_upscale.h")

#ifndef PLATFORM_WINDOWS
#define PLATFORM_WINDOWS
#endif
#include <windows.h>

#include "third_party/ffx/api/include/dx12/ffx_api_dx12.h"
#include "third_party/ffx/api/include/ffx_api.h"
#include "third_party/ffx/api/include/ffx_api_loader.h"
#include "third_party/ffx/upscalers/include/ffx_upscale.h"

#include <cmath>
#include <cstdlib>

namespace engine {

namespace {
PfnFfxCreateContext fn_create(void* p) { return reinterpret_cast<PfnFfxCreateContext>(p); }
PfnFfxDestroyContext fn_destroy(void* p) { return reinterpret_cast<PfnFfxDestroyContext>(p); }
PfnFfxQuery fn_query(void* p) { return reinterpret_cast<PfnFfxQuery>(p); }
PfnFfxDispatch fn_dispatch(void* p) { return reinterpret_cast<PfnFfxDispatch>(p); }
}  // namespace

Fsr::~Fsr() {
    drop();
    if (module_) FreeLibrary(static_cast<HMODULE>(module_));
}

bool Fsr::load(ID3D12Device* device) {
    if (module_) return create_ != nullptr;
    device_ = device;
    // Beside engine.exe, where the build copies it; the loader then finds the
    // upscaler DLL by name, and the application's own folder is the first
    // place Windows looks.
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe, n);
    const size_t slash = dir.find_last_of(L"\\/");
    dir = slash == std::wstring::npos ? L"" : dir.substr(0, slash + 1);
    HMODULE m = LoadLibraryW((dir + L"amd_fidelityfx_loader_dx12.dll").c_str());
    if (!m) {
        why_ = "amd_fidelityfx_loader_dx12.dll is not beside engine.exe (python -I tools/fsr/fetch_fsr.py, then build)";
        return false;
    }
    module_ = m;
    ffxFunctions f = {};
    ffxLoadFunctions(&f, m);
    if (!f.CreateContext || !f.DestroyContext || !f.Query || !f.Dispatch) {
        why_ = "the FFX loader is missing an entry point";
        return false;
    }
    create_ = reinterpret_cast<void*>(f.CreateContext);
    destroy_ = reinterpret_cast<void*>(f.DestroyContext);
    query_ = reinterpret_cast<void*>(f.Query);
    dispatch_ = reinterpret_cast<void*>(f.Dispatch);
    configure_ = reinterpret_cast<void*>(f.Configure);
    return true;
}

void Fsr::drop() {
    if (ctx_ && destroy_) {
        ffxContext c = ctx_;
        fn_destroy(destroy_)(&c, nullptr);
    }
    ctx_ = nullptr;
    ctx_w_ = ctx_h_ = 0;
}

bool Fsr::ensure(unsigned display_w, unsigned display_h) {
    if (!create_ || !device_) {
        why_ = create_ ? "no device" : "the loader is not loaded";
        return false;
    }
    if (ctx_ && ctx_w_ == display_w && ctx_h_ == display_h) return true;
    drop();
    ffxCreateBackendDX12Desc backend = {};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = device_;
    ffxCreateContextDescUpscaleVersion ver = {};
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    ver.header.pNext = &backend.header;
    ver.version = FFX_UPSCALER_VERSION;
    // WHICH VERSIONS THIS CARD AND DRIVER OFFER (the DLL holds FSR 4.1,
    // 3.1.6 and 2.3.4; 4.x needs a card and driver that run its network).
    // The newest is asked for by name rather than left to the default.
    available_.clear();
    ffxOverrideVersion pick = {};
    pick.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    {
        uint64_t count = 0;
        ffxQueryDescGetVersions gv = {};
        gv.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        gv.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        gv.device = device_;
        gv.outputCount = &count;
        fn_query(query_)(nullptr, &gv.header);
        if (count > 0 && count < 64) {
            uint64_t ids[64] = {};
            const char* names[64] = {};
            gv.versionIds = ids;
            gv.versionNames = names;
            fn_query(query_)(nullptr, &gv.header);
            int best = -1;
            for (uint64_t i = 0; i < count; ++i) {
                const std::string nm = names[i] ? names[i] : "?";
                available_ += (available_.empty() ? "" : ", ") + nm;
                // Version names are "4.1.2", "3.1.6", ...: the highest major wins.
                if (names[i] && (best < 0 || std::atoi(names[i]) > std::atoi(names[best]))) best = int(i);
            }
            if (best >= 0 && prefer_newest_) pick.versionId = ids[best];
        }
    }
    ffxCreateContextDescUpscale desc = {};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    desc.header.pNext = &ver.header;
    if (pick.versionId != 0) {
        pick.header.pNext = desc.header.pNext;
        desc.header.pNext = &pick.header;
    }
    // Linear HDR in nits, a depth that runs 0 near to 1 far with a far plane,
    // motion at the render size; FSR meters its own exposure for its internal
    // decisions (the picture's exposure is still ours, after it).
    desc.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE |
                 FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;
    desc.maxRenderSize.width = display_w;
    desc.maxRenderSize.height = display_h;
    desc.maxUpscaleSize.width = display_w;
    desc.maxUpscaleSize.height = display_h;
    ffxContext c = nullptr;
    const ffxReturnCode_t r = fn_create(create_)(&c, &desc.header, nullptr);
    if (r != FFX_API_RETURN_OK || !c) {
        why_ = "ffxCreateContext (upscale) returned " + std::to_string(r);
        return false;
    }
    ctx_ = c;
    ctx_w_ = display_w;
    ctx_h_ = display_h;
    // Which one the DLL chose for this card.
    ffxQueryGetProviderVersion pv = {};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    if (fn_query(query_)(&c, &pv.header) == FFX_API_RETURN_OK && pv.versionName)
        version_ = pv.versionName;
    else
        version_ = "FSR (version unknown)";
    why_.clear();
    return true;
}

void Fsr::jitter(uint64_t index, unsigned render_w, unsigned display_w, float& x, float& y) {
    x = y = 0.0f;
    if (!ctx_) return;
    ffxContext c = ctx_;
    int32_t phases = 8;
    ffxQueryDescUpscaleGetJitterPhaseCount pc = {};
    pc.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTERPHASECOUNT;
    pc.renderWidth = render_w;
    pc.displayWidth = display_w;
    pc.pOutPhaseCount = &phases;
    fn_query(query_)(&c, &pc.header);
    if (phases < 1) phases = 8;
    ffxQueryDescUpscaleGetJitterOffset jo = {};
    jo.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETJITTEROFFSET;
    jo.index = int32_t(index % uint64_t(phases));
    jo.phaseCount = phases;
    jo.pOutX = &x;
    jo.pOutY = &y;
    fn_query(query_)(&c, &jo.header);
}

bool Fsr::dispatch(const Inputs& in) {
    if (!ctx_) return false;
    ffxDispatchDescUpscale d = {};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = in.cmd;
    const uint32_t read = FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ;
    d.color = ffxApiGetResourceDX12(in.colour, read);
    d.depth = ffxApiGetResourceDX12(in.depth, read);
    // Our depth is R32_TYPELESS (a D32 target read as R32_FLOAT).
    d.depth.description.format = FFX_API_SURFACE_FORMAT_R32_FLOAT;
    d.motionVectors = ffxApiGetResourceDX12(in.motion, read);
    d.output = ffxApiGetResourceDX12(in.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    if (in.reactive) d.reactive = ffxApiGetResourceDX12(in.reactive, read);
    if (in.composition) d.transparencyAndComposition = ffxApiGetResourceDX12(in.composition, read);
    d.jitterOffset.x = in.jitter_x;
    d.jitterOffset.y = in.jitter_y;
    // Ours are uv, NOW minus LAST frame; FSR's go from this frame's pixel to
    // last frame's, in pixels: the render size, negated.
    d.motionVectorScale.x = -float(in.render_w);
    d.motionVectorScale.y = -float(in.render_h);
    d.renderSize.width = in.render_w;
    d.renderSize.height = in.render_h;
    d.upscaleSize.width = in.display_w;
    d.upscaleSize.height = in.display_h;
    d.enableSharpening = in.sharpness > 0.0f;
    d.sharpness = in.sharpness;
    d.frameTimeDelta = in.dt_ms;
    d.preExposure = 1.0f;
    d.reset = in.reset;
    d.cameraNear = in.near_m;
    d.cameraFar = in.far_m;
    d.cameraFovAngleVertical = in.fov_y;
    d.viewSpaceToMetersFactor = 1.0f;
    d.flags = 0;
    ffxContext c = ctx_;
    const ffxReturnCode_t r = fn_dispatch(dispatch_)(&c, &d.header);
    if (r != FFX_API_RETURN_OK) {
        why_ = "ffxDispatch (upscale) returned " + std::to_string(r);
        return false;
    }
    return true;
}

}  // namespace engine

#else  // no SDK

namespace engine {
Fsr::~Fsr() {}
bool Fsr::load(ID3D12Device*) {
    why_ = "built without the FSR SDK (python -I tools/fsr/fetch_fsr.py, then build)";
    return false;
}
void Fsr::drop() {}
bool Fsr::ensure(unsigned, unsigned) { return false; }
void Fsr::jitter(uint64_t, unsigned, unsigned, float& x, float& y) { x = y = 0.0f; }
bool Fsr::dispatch(const Inputs&) { return false; }
}  // namespace engine

#endif

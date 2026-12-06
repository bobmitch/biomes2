#include "engine/render/dred.h"

#include <wrl/client.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace engine {
namespace {

template <class T>
using ComPtr = Microsoft::WRL::ComPtr<T>;

// The operations DRED records. The enum is a flat list in d3d12.h and the
// names are not available at run time, so this is the table. An op past the
// end prints its number, which is still more use than nothing.
const char* op_name(D3D12_AUTO_BREADCRUMB_OP op) {
    static const char* kNames[] = {
        "SetMarker", "BeginEvent", "EndEvent", "DrawInstanced", "DrawIndexedInstanced",
        "ExecuteIndirect", "Dispatch", "CopyBufferRegion", "CopyTextureRegion", "CopyResource",
        "CopyTiles", "ResolveSubresource", "ClearRenderTargetView", "ClearUnorderedAccessView",
        "ClearDepthStencilView", "ResourceBarrier", "ExecuteBundle", "Present",
        "ResolveQueryData", "BeginSubmission", "EndSubmission", "DecodeFrame", "ProcessFrames",
        "AtomicCopyBufferUint", "AtomicCopyBufferUint64", "ResolveSubresourceRegion",
        "WriteBufferImmediate", "DecodeFrame1", "SetProtectedResourceSession", "DecodeFrame2",
        "ProcessFrames1", "BuildRaytracingAccelerationStructure",
        "EmitRaytracingAccelerationStructurePostbuildInfo", "CopyRaytracingAccelerationStructure",
        "DispatchRays", "InitializeMetaCommand", "ExecuteMetaCommand", "EstimateMotion",
        "ResolveMotionVectorHeap", "SetPipelineState1", "InitializeExtensionCommand",
        "ExecuteExtensionCommand", "DispatchMesh", "EncodeFrame", "ResolveEncoderOutputMetadata",
    };
    const size_t n = sizeof kNames / sizeof kNames[0];
    return size_t(op) < n ? kNames[size_t(op)] : "op?";
}

const char* alloc_name(D3D12_DRED_ALLOCATION_TYPE t) {
    switch (t) {
        case D3D12_DRED_ALLOCATION_TYPE_COMMAND_QUEUE: return "command queue";
        case D3D12_DRED_ALLOCATION_TYPE_COMMAND_ALLOCATOR: return "command allocator";
        case D3D12_DRED_ALLOCATION_TYPE_PIPELINE_STATE: return "pipeline state";
        case D3D12_DRED_ALLOCATION_TYPE_COMMAND_LIST: return "command list";
        case D3D12_DRED_ALLOCATION_TYPE_FENCE: return "fence";
        case D3D12_DRED_ALLOCATION_TYPE_DESCRIPTOR_HEAP: return "descriptor heap";
        case D3D12_DRED_ALLOCATION_TYPE_HEAP: return "heap";
        case D3D12_DRED_ALLOCATION_TYPE_QUERY_HEAP: return "query heap";
        case D3D12_DRED_ALLOCATION_TYPE_COMMAND_SIGNATURE: return "command signature";
        case D3D12_DRED_ALLOCATION_TYPE_PIPELINE_LIBRARY: return "pipeline library";
        case D3D12_DRED_ALLOCATION_TYPE_RESOURCE: return "RESOURCE";
        default: return "other";
    }
}

std::string narrow(const wchar_t* w) {
    if (!w) return std::string();
    std::string out;
    for (; *w; ++w) out.push_back(*w < 128 ? char(*w) : '?');
    return out;
}

const char* reason_text(HRESULT hr) {
    switch (hr) {
        case S_OK: return "S_OK (the device is fine)";
        case DXGI_ERROR_DEVICE_HUNG: return "DXGI_ERROR_DEVICE_HUNG (our commands did not finish: a TDR)";
        case DXGI_ERROR_DEVICE_REMOVED: return "DXGI_ERROR_DEVICE_REMOVED";
        case DXGI_ERROR_DEVICE_RESET: return "DXGI_ERROR_DEVICE_RESET (another app's fault)";
        case DXGI_ERROR_DRIVER_INTERNAL_ERROR: return "DXGI_ERROR_DRIVER_INTERNAL_ERROR";
        case DXGI_ERROR_INVALID_CALL: return "DXGI_ERROR_INVALID_CALL";
        default: return "an unlisted HRESULT";
    }
}

bool g_enabled = false;
bool g_contexts = false;

}  // namespace

void dred_enable() {
#ifdef __ID3D12DeviceRemovedExtendedDataSettings_INTERFACE_DEFINED__
    ComPtr<ID3D12DeviceRemovedExtendedDataSettings> s;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&s)))) return;
    s->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    s->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    g_enabled = true;
#ifdef __ID3D12DeviceRemovedExtendedDataSettings1_INTERFACE_DEFINED__
    // DRED 1.2: carry the marker strings through, which is what turns a bare
    // "Dispatch" in the report into the name of a pass. Older runtimes keep
    // the breadcrumbs and simply have no contexts.
    ComPtr<ID3D12DeviceRemovedExtendedDataSettings1> s1;
    if (SUCCEEDED(s.As(&s1))) {
        s1->SetBreadcrumbContextEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        g_contexts = true;
    }
#endif
#endif
}

HRESULT dred_device_state(ID3D12Device* device) {
    return device ? device->GetDeviceRemovedReason() : S_OK;
}

void name_object(ID3D12Object* obj, const char* name) {
    if (!obj || !name) return;
    wchar_t w[128];
    size_t i = 0;
    for (; name[i] && i < 127; ++i) w[i] = wchar_t(static_cast<unsigned char>(name[i]));
    w[i] = 0;
    obj->SetName(w);
}

void dred_marker(ID3D12GraphicsCommandList* cmd, const char* name) {
    if (!cmd || !name || !g_enabled) return;
    // DRED hands the string back as wchar_t (D3D12_DRED_BREADCRUMB_CONTEXT's
    // pContextString), so it goes in as PIX's UNICODE marker: metadata 0,
    // the wide string, its size in BYTES including the terminator.
    wchar_t w[64];
    size_t i = 0;
    for (; name[i] && i < 63; ++i) w[i] = wchar_t(static_cast<unsigned char>(name[i]));
    w[i] = 0;
    cmd->SetMarker(0, w, UINT((i + 1) * sizeof(wchar_t)));
}

bool dred_force_removal(ID3D12Device* device) {
#ifdef __ID3D12Device5_INTERFACE_DEFINED__
    ComPtr<ID3D12Device5> d5;
    if (device && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d5)))) {
        d5->RemoveDevice();
        return true;
    }
#endif
    return false;
}

bool dred_dump(ID3D12Device* device, HRESULT reason, const char* where, const char* path) {
    if (!device) return false;
    FILE* f = std::fopen(path, "w");
    if (!f) return false;
    std::fprintf(f, "THE DEVICE WENT AWAY.\n\n");
    std::fprintf(f, "noticed by: %s\n", where ? where : "?");
    std::fprintf(f, "reason:     0x%08lX  %s\n\n", static_cast<unsigned long>(reason),
                 reason_text(reason));
    std::fprintf(f, "DRED:       %s; pass names %s\n\n",
                 g_enabled ? "on" : "COULD NOT BE TURNED ON",
                 g_contexts ? "on" : "NOT AVAILABLE (this runtime has no DRED 1.2)");
    bool got = false, have_iface = false, had_lists = false;
#ifdef __ID3D12DeviceRemovedExtendedData1_INTERFACE_DEFINED__
    ComPtr<ID3D12DeviceRemovedExtendedData1> d;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d)))) {
        have_iface = true;
        D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 bc = {};
        if (SUCCEEDED(d->GetAutoBreadcrumbsOutput1(&bc)) && bc.pHeadAutoBreadcrumbNode) {
            got = true;
            had_lists = true;
            std::fprintf(f,
                         "--- AUTO-BREADCRUMBS -------------------------------------------\n"
                         "Per command list, how far the GPU got. The count is of ops it\n"
                         "FINISHED, so `>>` marks the one it was EXECUTING -- that is the\n"
                         "op that hung, not the one before it. `at:` names the last point\n"
                         "the frame passed before it (dred_marker).\n\n");
            for (const D3D12_AUTO_BREADCRUMB_NODE1* n = bc.pHeadAutoBreadcrumbNode; n;
                 n = n->pNext) {
                const std::string cl = n->pCommandListDebugNameA
                                           ? n->pCommandListDebugNameA
                                           : narrow(n->pCommandListDebugNameW);
                const std::string q = n->pCommandQueueDebugNameA
                                          ? n->pCommandQueueDebugNameA
                                          : narrow(n->pCommandQueueDebugNameW);
                const UINT32 done = n->pLastBreadcrumbValue ? *n->pLastBreadcrumbValue : 0;
                std::fprintf(f, "command list '%s' on queue '%s': %u of %u ops completed\n",
                             cl.empty() ? "<unnamed>" : cl.c_str(),
                             q.empty() ? "<unnamed>" : q.c_str(), done, n->BreadcrumbCount);
                if (done == n->BreadcrumbCount) {
                    std::fprintf(f, "  (this list finished; it is not the one that hung)\n\n");
                    continue;
                }
                // THE NAMED POINT BEFORE THE STALL, found over the whole
                // history rather than the printed window: it is the one
                // line that turns "Dispatch" into a pass, and a marker
                // further back than twenty ops is exactly when it is most
                // needed.
                {
                    const D3D12_DRED_BREADCRUMB_CONTEXT* best = nullptr;
                    for (UINT32 c = 0; c < n->BreadcrumbContextsCount; ++c)
                        if (n->pBreadcrumbContexts[c].BreadcrumbIndex <= done &&
                            (!best || n->pBreadcrumbContexts[c].BreadcrumbIndex >
                                          best->BreadcrumbIndex))
                            best = &n->pBreadcrumbContexts[c];
                    if (best)
                        std::fprintf(f, "  at: %s   (marked at op %u, %u ops before the stall)\n",
                                     narrow(best->pContextString).c_str(), best->BreadcrumbIndex,
                                     done - best->BreadcrumbIndex);
                    else
                        std::fprintf(f,
                                     "  at: <no marker before this point>  -- either this "
                                     "runtime has no DRED 1.2\n      contexts, or that stretch "
                                     "of the frame has no dred_marker in it.\n");
                }
                // The twenty before the stall and the ten after: enough to
                // see the pass without printing a whole frame.
                const UINT32 lo = done > 20u ? done - 20u : 0u;
                const UINT32 hi = done + 10u < n->BreadcrumbCount ? done + 10u : n->BreadcrumbCount;
                for (UINT32 i = lo; i < hi; ++i) {
                    std::fprintf(f, "  %s %5u  %s\n", i == done ? ">>" : "  ", i,
                                 op_name(n->pCommandHistory[i]));
                }
                // DRED 1.2's contexts, when the runtime fills them in.
                for (UINT32 c = 0; c < n->BreadcrumbContextsCount; ++c) {
                    const D3D12_DRED_BREADCRUMB_CONTEXT& ctx = n->pBreadcrumbContexts[c];
                    if (ctx.BreadcrumbIndex >= lo && ctx.BreadcrumbIndex < hi)
                        std::fprintf(f, "     context at %u: %s\n", ctx.BreadcrumbIndex,
                                     narrow(ctx.pContextString).c_str());
                }
                std::fprintf(f, "\n");
            }
        }
        D3D12_DRED_PAGE_FAULT_OUTPUT1 pf = {};
        if (SUCCEEDED(d->GetPageFaultAllocationOutput1(&pf))) {
            std::fprintf(f, "--- PAGE FAULT -------------------------------------------------\n");
            if (!pf.PageFaultVA) {
                std::fprintf(f,
                             "no faulting address. The GPU did not read out of bounds; it\n"
                             "simply did not finish in time, so look at the op above for\n"
                             "something that can run long rather than for a bad binding.\n\n");
            } else {
                got = true;
                std::fprintf(f, "address 0x%llX\n\n",
                             static_cast<unsigned long long>(pf.PageFaultVA));
                auto list = [&](const char* title, const D3D12_DRED_ALLOCATION_NODE1* head) {
                    std::fprintf(f, "%s:\n", title);
                    int n = 0;
                    for (const D3D12_DRED_ALLOCATION_NODE1* a = head; a && n < 24;
                         a = a->pNext, ++n) {
                        const std::string nm =
                            a->ObjectNameA ? a->ObjectNameA : narrow(a->ObjectNameW);
                        std::fprintf(f, "  %-18s %s\n", alloc_name(a->AllocationType),
                                     nm.empty() ? "<unnamed>" : nm.c_str());
                    }
                    if (!n) std::fprintf(f, "  (none)\n");
                    std::fprintf(f, "\n");
                };
                list("live allocations the address falls in", pf.pHeadExistingAllocationNode);
                list("recently FREED allocations it falls in", pf.pHeadRecentFreedAllocationNode);
            }
        }
    }
#endif
    // WHICH silence this is matters, and one message for all three would
    // mislead exactly when it is being read in anger.
    if (!got) {
        if (!g_enabled)
            std::fprintf(f,
                         "DRED COULD NOT BE TURNED ON: D3D12GetDebugInterface refused the\n"
                         "settings interface, so nothing was recorded. It needs Windows 10\n"
                         "1809 or later, and dred_enable() must run BEFORE the device is\n"
                         "created.\n");
        else if (!have_iface)
            std::fprintf(f,
                         "DRED was on, but this device has no ID3D12DeviceRemovedExtendedData1\n"
                         "to read it back from.\n");
        else
            std::fprintf(f,
                         "DRED was on and recorded NO UNFINISHED COMMAND LIST: the GPU had\n"
                         "completed everything it was given. So the device did not go down\n"
                         "inside our own work -- a driver reset from elsewhere, or a removal\n"
                         "asked for on purpose (BIOMES_FAKE_DEVICE_LOSS). A hang in OUR\n"
                         "commands leaves a list part way through, named above with the op\n"
                         "it stopped on.\n");
    }
    std::fclose(f);
    return got;
}

}  // namespace engine

#pragma once
// ---------------------------------------------------------------------------
// DRED: Device Removed Extended Data -- what the GPU was doing when it died.
//
// WHY THIS EXISTS. A play session froze placing a campfire (2026-12-06) and
// the Windows System log named it a TDR: "Display driver stopped responding
// and has successfully recovered", with a D3DDRED2 fault bucket. The engine
// itself said NOTHING -- it had no idea the device had gone -- and the only
// evidence was in an event log nobody thinks to read. CLAUDE.md has warned
// since M1 that a D3D12 misuse here "showed up as DXGI_ERROR_DEVICE_HUNG,
// indistinguishable from an infinite loop in the field function", and that
// is still true because there was no instrument. This is the instrument.
//
// IT WORKS WITHOUT THE DEBUG LAYER, which is the whole reason it is worth
// having on this machine: DRED is part of the core D3D12 runtime (Windows 10
// 1809 and later), where the validation layer is an optional SDK component
// that is not installed here. --debuglayer prints nothing; this does.
//
// WHAT IT GIVES YOU. Auto-breadcrumbs are a per-command-list history of the
// operations the GPU has actually COMPLETED, with a count of how far it got
// -- so the op it stopped on is named, and the dozen before it give the pass
// it was in. The page-fault output names the ALLOCATION a bad address fell
// in, which is why `name_object` below matters: an unnamed resource reads as
// "<unnamed>" in the one report that needed it.
//
// The cost is a small per-operation write by the driver and is paid only
// while a frame runs; it is on ALWAYS, not behind a flag, because a hang
// that needs a special build to diagnose is a hang nobody diagnoses.
// ---------------------------------------------------------------------------
#include <d3d12.h>

#include <string>

namespace engine {

// Before D3D12CreateDevice, and it must be before: DRED is configured on the
// process, and a device created first is not covered.
void dred_enable();

// Write what the device was doing to `path`. `reason` is
// GetDeviceRemovedReason()'s HRESULT; `where` says which call noticed.
// Returns false if DRED had nothing (an old runtime, or no removal).
bool dred_dump(ID3D12Device* device, HRESULT reason, const char* where, const char* path);

// S_OK unless the device has gone. Cheap: one call, no allocation.
HRESULT dred_device_state(ID3D12Device* device);

// A debug name on a resource, so the page-fault report can say what it was
// rather than "<unnamed>". Costs nothing at run time.
void name_object(ID3D12Object* obj, const char* name);

// Name the point the frame has reached, so DRED's breadcrumbs carry it and
// the report can say WHICH PASS the GPU stopped in instead of leaving a bare
// "Dispatch" to be identified by counting operations against the source.
// That is what the first real hang report cost: a compute dispatch, op 40 of
// 333, and no way to name it.
//
// It is emitted ALWAYS, not only when the profiler is on, because a hang is
// not opt-in. Without a capture tool attached SetMarker does nothing but
// leave the string for DRED.
void dred_marker(ID3D12GraphicsCommandList* cmd, const char* name);

// Take the device away ON PURPOSE (ID3D12Device5::RemoveDevice), so the
// detection and the dump can be exercised without hanging a real GPU --
// BIOMES_FAKE_DEVICE_LOSS=<frame> is the switch. A report nobody has ever
// seen produced is a report that does not work, and this class of bug
// offers no second chance to find that out.
bool dred_force_removal(ID3D12Device* device);

}  // namespace engine

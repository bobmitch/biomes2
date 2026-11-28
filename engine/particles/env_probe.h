#pragma once
// `engine.exe --env-probe` (ADR-008 phase 1): runs engine/particles/
// environment.h's shared functions as C++ and as HLSL over one table of
// cases and compares them with a tolerance, the way --probe-field compares
// the field function. Writes `path`; returns the number of disagreements,
// which is the process's exit code, so CI can read it.
//
// It builds its own bare compute device and needs no window, no world and
// no renderer.
#include <string>

namespace engine {
int run_env_probe(const char* path);
}

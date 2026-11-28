#pragma once
// `engine.exe --particle-test` (ADR-008 phase 2): the particle table.
//
// Section A runs on a table the test WRITES ITSELF, as --survival-test
// does, so retuning game/data/particles.json moves nothing here: what a
// row means, that the vocabulary composes, and that every way of writing
// a bad row is refused with an error naming it. Section B then loads the
// shipping table and prints what it holds.
//
// Writes `path`; returns the number of failures, which is the exit code.
#include <string>

namespace engine {
int run_particle_test(const char* path);
}

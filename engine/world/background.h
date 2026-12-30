// WORK THAT CAN WAIT, on threads of its own: trees and rocks placed, ground and navmesh made. A
// server on a machine with a processor or two asks for it to give way (`gives_way`), or it is the
// step that waits, and everybody in the world with it. The game does not ask: it has cores enough,
// and wants its world there soon. Linux alone, which is where servers run.
#ifndef ENGINE_WORLD_BACKGROUND_H
#define ENGINE_WORLD_BACKGROUND_H

#include <atomic>

#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace engine {
namespace background {

// Set before the threads are begun.
inline std::atomic<bool> gives_way{false};

// First thing in a thread that does such work.
inline void begin() {
#ifdef __linux__
    // Linux keeps this by the thread, whatever its page in the manual is called.
    if (gives_way) (void)setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), 10);
#endif
}

}  // namespace background
}  // namespace engine

#endif

#pragma once

#include <cstddef>
#include <cstdint>
#include <sys/types.h>

namespace raven {

// Memory the guest's Linux side mapped without the runtime, such as what a graphics driver running in the guest gives the program to
// read and write: the runtime's own tables of regions do not know it, the kernel does.

// Whether every page of the range is mapped in the task, readable, and writable too when `writing`.
bool side_memory_open(pid_t task, uint64_t address, size_t size, bool writing);
// Copies between the runtime and such memory; false when any of it cannot be reached.
bool read_side_memory(pid_t task, uint64_t address, void *into, size_t size);
bool write_side_memory(pid_t task, uint64_t address, const void *from, size_t size);

}

#pragma once

#include "cpu/native_cpu.h"
#include "pe/module_set.h"

#include <filesystem>

namespace raven {

// Has the guest, born with the host's C library, load its Vulkan library (graphics/vulkan_inprocess.c) and points every export of the
// runtime's vulkan-1.dll at that library's entries, so the program's Vulkan calls run in its own process. Returns how many exports
// reach a command; 0 for a guest without a Linux side or whose tasks the runtime traces, whose calls stay with the runtime's bridge.
size_t place_vulkan_in_guest(NativeProcess &process, PEModule &provider, const std::filesystem::path &library);

}

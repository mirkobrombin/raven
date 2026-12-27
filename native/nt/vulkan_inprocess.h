#pragma once

#include "cpu/native_cpu.h"
#include "pe/module_set.h"

#include <filesystem>

namespace raven {

// Has the guest, born with the host's C library, load its Vulkan library (graphics/vulkan_inprocess.c) and points every export of the
// runtime's vulkan-1.dll at that library's entries, so the program's Vulkan calls run in its own process. The calling thread is bound to
// the Linux side and before its first instruction or in an API call; other threads may run the exports meanwhile. Returns how many
// exports reach a command.
size_t place_vulkan_in_guest(NativeProcess &process, PEModule &provider, const std::filesystem::path &library);

}

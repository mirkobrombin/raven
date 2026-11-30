#pragma once

// What the files of the guest's Vulkan library (vulkan_inprocess*.c) share: the commands' tables (vulkan_inprocess.inc) and the way a
// Windows entry runs Linux code.
#define VK_NO_PROTOTYPES
#include <stdint.h>
#include <vulkan/vulkan_core.h>

#define WINAPI __attribute__((ms_abi))

extern const char *const command_names[];
extern void *driver[];
extern unsigned char exported[];
extern void *const entries[];

// Runs function(record) as Linux code, on the thread's Linux stack (see cpu/linux_side.h).
void linux_call(uint64_t (*function)(void *), void *record);
// The driver's command for a name the library has an entry for; null for any other name.
void *driver_command(const char *name);

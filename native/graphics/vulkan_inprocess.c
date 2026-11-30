// The Vulkan commands a program runs in its own process: a Linux library the guest with the host's C library loads, whose Windows
// entries take the place of the exports of vulkan-1.dll. Each entry runs the driver's command through the Linux side's unix_call, so
// the program's Vulkan calls reach the driver without leaving the process or stopping for the runtime.
//
// The driver's command for each name is the loader's own export when it has one, which finds the device's driver for any handle.
// Built without stack protection: the entries begin in Windows code, where FS holds nothing the code may read.
#define _GNU_SOURCE
#define VK_NO_PROTOTYPES
#include <dlfcn.h>
#include <stdint.h>
#include <vulkan/vulkan_core.h>

#include "cpu/linux_side.h"
#include "graphics/vulkan_inprocess.h"

#define WINAPI __attribute__((ms_abi))

static WINAPI uint64_t (*unix_call)(uint64_t (*)(void *), void *);

static void linux_call(uint64_t (*function)(void *), void *record)
{
	unix_call(function, record);
}

static PFN_vkGetInstanceProcAddr instance_proc;

#include "vulkan_inprocess.inc"

// Run through unix_call by the runtime: loads the driver's loader and answers the names and Windows entries of the commands.
__attribute__((visibility("default"))) uint64_t raven_vulkan_inprocess(void *record)
{
	struct raven_vulkan_inprocess *const r = record;
	if (r->version != RAVEN_VULKAN_INPROCESS_VERSION)
		return 0;
	const struct raven_linux_side *const side = (const struct raven_linux_side *)(uintptr_t)r->side;
	unix_call = (WINAPI uint64_t (*)(uint64_t (*)(void *), void *))(uintptr_t)side->unix_call;
	void *const loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!loader)
		return 0;
	instance_proc = (PFN_vkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr");
	if (!instance_proc)
		return 0;
	for (int index = 0; index < RAVEN_VK_COMMANDS; ++index) {
		driver[index] = dlsym(loader, command_names[index]);
		exported[index] = driver[index] != 0;
		// The commands with no instance: the loader answers them for a null one.
		if (!driver[index])
			driver[index] = (void *)instance_proc(VK_NULL_HANDLE, command_names[index]);
	}
	r->count = RAVEN_VK_COMMANDS;
	r->names = (uint64_t)(uintptr_t)command_names;
	r->entries = (uint64_t)(uintptr_t)entries;
	return 1;
}

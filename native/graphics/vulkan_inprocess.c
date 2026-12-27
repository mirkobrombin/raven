// The Vulkan commands a program runs in its own process: a Linux library the guest with the host's C library loads, whose Windows
// entries take the place of the exports of vulkan-1.dll. Each entry runs the driver's command through the Linux side's unix_call, so
// the program's Vulkan calls reach the driver without leaving the process or stopping for the runtime.
//
// The driver's command for each name is the loader's own export when it has one, which finds the device's driver for any handle;
// otherwise the command vkGetInstanceProcAddr or vkGetDeviceProcAddr last answered for that name, so a command only an extension
// has follows the device it was last asked of.
// Built without stack protection: the entries begin in Windows code, where FS holds nothing the code may read.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include "cpu/linux_side.h"
#include "graphics/blit_filter.h"
#include "graphics/driver_memory.h"
#include "graphics/vulkan_inprocess.h"
#include "graphics/vulkan_inprocess_library.h"

static WINAPI uint64_t (*unix_call)(uint64_t (*)(void *), void *);

void linux_call(uint64_t (*function)(void *), void *record)
{
	unix_call(function, record);
}

uint64_t vulkan_doors[RAVEN_VULKAN_DOORS];

struct allocation_record {
	size_t size;
	void *memory;
};

static uint64_t linux_allocation(void *record)
{
	struct allocation_record *const r = record;
	if (r->size)
		r->memory = malloc(r->size);
	else
		free(r->memory);
	return 0;
}

void *linux_allocate(size_t size)
{
	struct allocation_record record = {size ? size : 1, 0};
	linux_call(linux_allocation, &record);
	return record.memory;
}

void linux_free(void *memory)
{
	struct allocation_record record = {0, memory};
	linux_call(linux_allocation, &record);
}

static PFN_vkGetInstanceProcAddr instance_proc;

#include "vulkan_inprocess.inc"

static int compare_name(const void *key, const void *item)
{
	return strcmp(key, *(const char *const *)item);
}

int command_index(const char *name)
{
	const char *const *const found = bsearch(name, command_names, RAVEN_VK_COMMANDS, sizeof *command_names, compare_name);
	return found ? (int)(found - command_names) : -1;
}

void *driver_command(const char *name)
{
	const int index = command_index(name);
	return index < 0 ? 0 : driver[index];
}

// What a vkGet*ProcAddr answers: the entry for a command the driver has, or nothing. The entry keeps the driver's command it was
// given unless the loader exports one for the name.
static PFN_vkVoidFunction entry_for(const char *name, PFN_vkVoidFunction function)
{
	const int index = function ? command_index(name) : -1;
	if (index < 0)
		return 0;
	if (!exported[index])
		driver[index] = (void *)function;
	return (PFN_vkVoidFunction)entries[index];
}

struct proc_record {
	uint64_t handle;
	const char *name;
	PFN_vkVoidFunction result;
};

static uint64_t linux_instance_proc(void *record)
{
	struct proc_record *const r = record;
	r->result = own_entry(r->name);
	if (!r->result)
		r->result = entry_for(r->name, instance_proc((VkInstance)(uintptr_t)r->handle, r->name));
	return 0;
}

static uint64_t linux_device_proc(void *record)
{
	struct proc_record *const r = record;
	const PFN_vkGetDeviceProcAddr device_proc = (PFN_vkGetDeviceProcAddr)driver[command_index("vkGetDeviceProcAddr")];
	if (!device_answers((VkDevice)(uintptr_t)r->handle, r->name))
		return 0;
	r->result = own_entry(r->name);
	if (!r->result)
		r->result = entry_for(r->name, device_proc((VkDevice)(uintptr_t)r->handle, r->name));
	return 0;
}

WINAPI PFN_vkVoidFunction hand_vkGetInstanceProcAddr(VkInstance instance, const char *name)
{
	struct proc_record record = {(uint64_t)(uintptr_t)instance, name, 0};
	linux_call(linux_instance_proc, &record);
	return record.result;
}

WINAPI PFN_vkVoidFunction hand_vkGetDeviceProcAddr(VkDevice device, const char *name)
{
	struct proc_record record = {(uint64_t)(uintptr_t)device, name, 0};
	linux_call(linux_device_proc, &record);
	return record.result;
}

// Run through unix_call by the runtime: loads the driver's loader and answers the names and Windows entries of the commands.
__attribute__((visibility("default"))) uint64_t raven_vulkan_inprocess(void *record)
{
	struct raven_vulkan_inprocess *const r = record;
	if (r->version != RAVEN_VULKAN_INPROCESS_VERSION)
		return 0;
	const struct raven_linux_side *const side = (const struct raven_linux_side *)(uintptr_t)r->side;
	unix_call = (WINAPI uint64_t (*)(uint64_t (*)(void *), void *))(uintptr_t)side->unix_call;
	keep_driver_memory();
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
	memcpy(vulkan_doors, r->doors, sizeof vulkan_doors);
	// The vulkan_win32.h commands follow the generated ones.
	const char **const names = malloc((RAVEN_VK_COMMANDS + RAVEN_VK_WIN32_COMMANDS) * sizeof *names);
	void **const all = malloc((RAVEN_VK_COMMANDS + RAVEN_VK_WIN32_COMMANDS) * sizeof *all);
	if (!names || !all)
		return 0;
	memcpy(names, command_names, RAVEN_VK_COMMANDS * sizeof *names);
	memcpy(names + RAVEN_VK_COMMANDS, win32_names, RAVEN_VK_WIN32_COMMANDS * sizeof *names);
	memcpy(all, entries, RAVEN_VK_COMMANDS * sizeof *all);
	memcpy(all + RAVEN_VK_COMMANDS, win32_entries, RAVEN_VK_WIN32_COMMANDS * sizeof *all);
	r->count = RAVEN_VK_COMMANDS + RAVEN_VK_WIN32_COMMANDS;
	r->names = (uint64_t)(uintptr_t)names;
	r->entries = (uint64_t)(uintptr_t)all;
	return 1;
}

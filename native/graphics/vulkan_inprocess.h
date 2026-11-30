#pragma once

#include <stdint.h>

// The record the runtime hands raven_vulkan_inprocess in the guest's Vulkan library (vulkan_inprocess.c) through unix_call: the
// guest's Linux side and the runtime's doors, and back the commands' names and Windows entries, both arrays of `count` addresses in the
// guest.
#define RAVEN_VULKAN_INPROCESS_VERSION 2
#define RAVEN_VULKAN_INPROCESS_LIBRARY "raven-vulkan-linux.so"

// The doors: private exports of the runtime's vulkan-1.dll the library calls from Windows code for what only the runtime knows, as a
// window's client area (see VulkanPresenter). By number, and their names in the same order.
#define RAVEN_VULKAN_DOOR_EXTENT 0
#define RAVEN_VULKAN_DOORS 1
#define RAVEN_VULKAN_DOOR_NAMES {"raven_vulkan_extent"}

struct raven_vulkan_inprocess {
	uint64_t version;
	uint64_t side;
	uint64_t count, names, entries;
	uint64_t doors[RAVEN_VULKAN_DOORS];
};

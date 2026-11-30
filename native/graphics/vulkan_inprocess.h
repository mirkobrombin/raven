#pragma once

#include <stdint.h>

// The record the runtime hands raven_vulkan_inprocess in the guest's Vulkan library (vulkan_inprocess.c) through unix_call: the
// guest's Linux side, and back the commands' names and Windows entries, both arrays of `count` addresses in the guest.
#define RAVEN_VULKAN_INPROCESS_VERSION 1
#define RAVEN_VULKAN_INPROCESS_LIBRARY "raven-vulkan-linux.so"

struct raven_vulkan_inprocess {
	uint64_t version;
	uint64_t side;
	uint64_t count, names, entries;
};

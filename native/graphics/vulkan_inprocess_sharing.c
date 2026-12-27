// Memory a program shares by Windows handles, which no Linux driver knows: the driver shares it by an opaque file descriptor, and the
// runtime, whose handle table is the program's, keeps that descriptor behind an NT handle or a global number (GpuShare in
// nt/gpu_share.h). So the handle types of a call are changed for the driver and back, and handles go through the runtime's doors.
#define _GNU_SOURCE
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "graphics/vulkan_inprocess.h"
#include "graphics/vulkan_inprocess_library.h"

#define WINDOWS_HANDLES (VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT | VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT)
#define HOST_HANDLES VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT

// VkImportMemoryWin32HandleInfoKHR and VkMemoryGetWin32HandleInfoKHR, whose header needs Windows' own.
struct win32_import {
	VkStructureType sType;
	const void *pNext;
	uint32_t type;
	uint64_t handle;
	const uint16_t *name;
};

struct win32_get {
	VkStructureType sType;
	const void *pNext;
	VkDeviceMemory memory;
	uint32_t type;
};

static uint32_t *handle_types(VkBaseOutStructure *link)
{
	switch (link->sType) {
	case VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO:
		return &((VkExternalMemoryImageCreateInfo *)link)->handleTypes;
	case VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO:
		return &((VkExternalMemoryBufferCreateInfo *)link)->handleTypes;
	case VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO:
		return &((VkExportMemoryAllocateInfo *)link)->handleTypes;
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO:
		return (uint32_t *)&((VkPhysicalDeviceExternalImageFormatInfo *)link)->handleType;
	default:
		return 0;
	}
}

size_t host_handle_types(const void *chain, struct handle_change *changed)
{
	size_t count = 0;
	for (VkBaseOutStructure *link = (VkBaseOutStructure *)chain; link && count < RAVEN_HANDLE_CHANGES; link = link->pNext) {
		uint32_t *const types = handle_types(link);
		if (!types || !(*types & WINDOWS_HANDLES))
			continue;
		changed[count++] = (struct handle_change){types, *types};
		*types = (*types & ~(uint32_t)WINDOWS_HANDLES) | HOST_HANDLES;
	}
	return count;
}

void windows_handle_types(const struct handle_change *changed, size_t count)
{
	while (count-- > 0)
		*changed[count].types = changed[count].asked;
}

static uint32_t answered_types(uint32_t host)
{
	return (host & ~(uint32_t)HOST_HANDLES) | (host & HOST_HANDLES ? WINDOWS_HANDLES : 0);
}

static void answer_types(VkExternalMemoryProperties *properties)
{
	properties->exportFromImportedHandleTypes = answered_types(properties->exportFromImportedHandleTypes);
	properties->compatibleHandleTypes = answered_types(properties->compatibleHandleTypes);
}

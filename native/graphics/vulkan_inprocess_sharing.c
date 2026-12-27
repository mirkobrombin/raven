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

// The memory that has a handle or was opened from one, with the global number of its resource in the runtime.
struct shared_memory {
	struct shared_memory *next;
	VkDeviceMemory memory;
	uint32_t number;
};
static struct shared_memory *shared;
static pthread_mutex_t shared_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t door(int number, void *record)
{
	return ((WINAPI uint64_t (*)(void *))(uintptr_t)vulkan_doors[number])(record);
}

struct memory_record {
	VkDevice device;
	const void *info;
	VkDeviceMemory memory;
	VkResult result;
	uint32_t number;
	int fd;
};

static void keep(VkDeviceMemory memory, uint32_t number)
{
	struct shared_memory *const item = malloc(sizeof *item);
	if (!item)
		return;
	pthread_mutex_lock(&shared_lock);
	*item = (struct shared_memory){shared, memory, number};
	shared = item;
	pthread_mutex_unlock(&shared_lock);
}

static uint64_t linux_allocate_memory(void *record)
{
	struct memory_record *const r = record;
	VkMemoryAllocateInfo info = *(const VkMemoryAllocateInfo *)r->info;
	VkBaseOutStructure *previous = (VkBaseOutStructure *)&info, *over = 0;
	VkImportMemoryFdInfoKHR import = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, 0, HOST_HANDLES, r->fd};
	if (r->fd >= 0) {
		while (previous->pNext->sType != VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR)
			previous = previous->pNext;
		over = previous->pNext;
		import.pNext = over->pNext;
		previous->pNext = (VkBaseOutStructure *)&import;
	}
	struct handle_change changed[RAVEN_HANDLE_CHANGES];
	const size_t count = host_handle_types(info.pNext, changed);
	r->result = ((PFN_vkAllocateMemory)driver_command("vkAllocateMemory"))(r->device, &info, 0, &r->memory);
	windows_handle_types(changed, count);
	if (!over)
		return 0;
	previous->pNext = over;
	// A successful import owns the descriptor.
	if (r->result == VK_SUCCESS)
		keep(r->memory, r->number);
	else
		close(r->fd);
	return 0;
}

WINAPI VkResult hand_vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *allocator,
	VkDeviceMemory *made)
{
	(void)allocator;
	struct memory_record record = {device, info, VK_NULL_HANDLE, VK_SUCCESS, 0, -1};
	for (const VkBaseInStructure *link = info->pNext; link; link = link->pNext)
		if (link->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR) {
			const struct win32_import *const import = (const void *)link;
			struct raven_vulkan_share share = {0, -1, import->type, 0, import->handle};
			if (door(RAVEN_VULKAN_DOOR_OPEN, &share) != VK_SUCCESS)
				return VK_ERROR_INVALID_EXTERNAL_HANDLE;
			record.fd = share.fd;
			record.number = share.number;
			break;
		}
	linux_call(linux_allocate_memory, &record);
	if (record.result == VK_SUCCESS)
		*made = record.memory;
	else if (record.number)
		door(RAVEN_VULKAN_DOOR_FORGET, (void *)(uintptr_t)record.number);
	return record.result;
}

// Takes one resource of the memory off the list, or frees the memory once it has none: another thread can get the same handle for new
// memory as soon as the driver freed it.
static uint64_t linux_free_memory(void *record)
{
	struct memory_record *const r = record;
	r->number = 0;
	pthread_mutex_lock(&shared_lock);
	for (struct shared_memory **at = &shared; *at; at = &(*at)->next)
		if ((*at)->memory == r->memory) {
			struct shared_memory *const item = *at;
			r->number = item->number;
			*at = item->next;
			free(item);
			break;
		}
	pthread_mutex_unlock(&shared_lock);
	if (!r->number)
		((PFN_vkFreeMemory)driver_command("vkFreeMemory"))(r->device, r->memory, 0);
	return 0;
}

WINAPI void hand_vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks *allocator)
{
	(void)allocator;
	if (memory == VK_NULL_HANDLE)
		return;
	struct memory_record record = {device, 0, memory, VK_SUCCESS, 0, -1};
	do {
		linux_call(linux_free_memory, &record);
		if (record.number)
			door(RAVEN_VULKAN_DOOR_FORGET, (void *)(uintptr_t)record.number);
	} while (record.number);
}

// The number of the memory's resource when it has one, or a new descriptor of the memory from the driver.
static uint64_t linux_export_memory(void *record)
{
	struct memory_record *const r = record;
	pthread_mutex_lock(&shared_lock);
	for (const struct shared_memory *at = shared; at && !r->number; at = at->next)
		if (at->memory == r->memory)
			r->number = at->number;
	pthread_mutex_unlock(&shared_lock);
	if (r->number)
		return 0;
	const PFN_vkGetMemoryFdKHR memory_fd = (PFN_vkGetMemoryFdKHR)((PFN_vkGetDeviceProcAddr)driver_command("vkGetDeviceProcAddr"))(r->device,
		"vkGetMemoryFdKHR");
	const VkMemoryGetFdInfoKHR get = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, 0, r->memory, HOST_HANDLES};
	r->result = memory_fd ? memory_fd(r->device, &get, &r->fd) : VK_ERROR_EXTENSION_NOT_PRESENT;
	return 0;
}

static uint64_t linux_exported_memory(void *record)
{
	const struct memory_record *const r = record;
	close(r->fd);
	if (r->result == VK_SUCCESS)
		keep(r->memory, r->number);
	return 0;
}

static uint64_t linux_process(void *record)
{
	*(int32_t *)record = getpid();
	return 0;
}

WINAPI VkResult win32_memory_handle(VkDevice device, const void *info, uint64_t *handle)
{
	const struct win32_get *const get = info;
	if (!(get->type & WINDOWS_HANDLES))
		return VK_ERROR_INVALID_EXTERNAL_HANDLE;
	struct memory_record record = {device, 0, get->memory, VK_SUCCESS, 0, -1};
	linux_call(linux_export_memory, &record);
	if (record.result != VK_SUCCESS)
		return record.result;
	struct raven_vulkan_share share = {0, record.fd, get->type, record.number, 0};
	linux_call(linux_process, &share.process);
	record.result = (VkResult)(int32_t)door(RAVEN_VULKAN_DOOR_SHARE, &share);
	record.number = share.number;
	if (record.fd >= 0)
		linux_call(linux_exported_memory, &record);
	if (record.result == VK_SUCCESS)
		*handle = share.handle;
	return record.result;
}

// Semaphores are not exchanged as Windows handles yet. Translation layers ask for the handles of every shared resource whether or not the
// extensions were enabled, so they get a clean failure.
WINAPI VkResult win32_semaphore_handle(VkDevice device, const void *info, uint64_t *handle)
{
	(void)device;
	(void)info;
	(void)handle;
	return VK_ERROR_OUT_OF_HOST_MEMORY;
}

WINAPI VkResult win32_import_semaphore(VkDevice device, const void *info)
{
	(void)device;
	(void)info;
	return VK_ERROR_INVALID_EXTERNAL_HANDLE;
}

// The commands that only describe external memory: `chain` holds the handle types asked about, `answers` what the driver says of them.
struct query_record {
	const char *name;
	uint64_t handle;
	const void *info, *chain;
	void *answer;
	VkResult result;
};

static uint64_t linux_create_buffer(void *record)
{
	struct query_record *const r = record;
	struct handle_change changed[RAVEN_HANDLE_CHANGES];
	const size_t count = host_handle_types(r->chain, changed);
	r->result = ((PFN_vkCreateBuffer)driver_command("vkCreateBuffer"))((VkDevice)(uintptr_t)r->handle, r->info, 0, r->answer);
	windows_handle_types(changed, count);
	return 0;
}

WINAPI VkResult hand_vkCreateBuffer(VkDevice device, const VkBufferCreateInfo *info, const VkAllocationCallbacks *allocator, VkBuffer *made)
{
	(void)allocator;
	struct query_record record = {0, (uintptr_t)device, info, info->pNext, made, VK_SUCCESS};
	linux_call(linux_create_buffer, &record);
	return record.result;
}

static uint64_t linux_image_format(void *record)
{
	struct query_record *const r = record;
	struct handle_change changed[RAVEN_HANDLE_CHANGES];
	const size_t count = host_handle_types(r->chain, changed);
	r->result = ((PFN_vkGetPhysicalDeviceImageFormatProperties2)driver_command(r->name))((VkPhysicalDevice)(uintptr_t)r->handle, r->info,
		r->answer);
	windows_handle_types(changed, count);
	for (VkBaseOutStructure *link = count ? r->answer : 0; link; link = link->pNext)
		if (link->sType == VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES)
			answer_types(&((VkExternalImageFormatProperties *)link)->externalMemoryProperties);
	return 0;
}

WINAPI VkResult hand_vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice device, const VkPhysicalDeviceImageFormatInfo2 *info,
	VkImageFormatProperties2 *properties)
{
	struct query_record record = {"vkGetPhysicalDeviceImageFormatProperties2", (uintptr_t)device, info, info->pNext, properties, VK_SUCCESS};
	linux_call(linux_image_format, &record);
	return record.result;
}

WINAPI VkResult hand_vkGetPhysicalDeviceImageFormatProperties2KHR(VkPhysicalDevice device, const VkPhysicalDeviceImageFormatInfo2 *info,
	VkImageFormatProperties2 *properties)
{
	struct query_record record = {"vkGetPhysicalDeviceImageFormatProperties2KHR", (uintptr_t)device, info, info->pNext, properties, VK_SUCCESS};
	linux_call(linux_image_format, &record);
	return record.result;
}

static uint64_t linux_external_buffer(void *record)
{
	struct query_record *const r = record;
	VkPhysicalDeviceExternalBufferInfo info = *(const VkPhysicalDeviceExternalBufferInfo *)r->info;
	const int asked = (info.handleType & WINDOWS_HANDLES) != 0;
	if (asked)
		info.handleType = HOST_HANDLES;
	((PFN_vkGetPhysicalDeviceExternalBufferProperties)driver_command(r->name))((VkPhysicalDevice)(uintptr_t)r->handle, &info, r->answer);
	if (asked)
		answer_types(&((VkExternalBufferProperties *)r->answer)->externalMemoryProperties);
	return 0;
}

WINAPI void hand_vkGetPhysicalDeviceExternalBufferProperties(VkPhysicalDevice device, const VkPhysicalDeviceExternalBufferInfo *info,
	VkExternalBufferProperties *properties)
{
	struct query_record record = {"vkGetPhysicalDeviceExternalBufferProperties", (uintptr_t)device, info, 0, properties, VK_SUCCESS};
	linux_call(linux_external_buffer, &record);
}

WINAPI void hand_vkGetPhysicalDeviceExternalBufferPropertiesKHR(VkPhysicalDevice device, const VkPhysicalDeviceExternalBufferInfo *info,
	VkExternalBufferProperties *properties)
{
	struct query_record record = {"vkGetPhysicalDeviceExternalBufferPropertiesKHR", (uintptr_t)device, info, 0, properties, VK_SUCCESS};
	linux_call(linux_external_buffer, &record);
}

// What an image or a buffer not made yet will need: both commands take their information, whose create info has the chain.
static uint64_t linux_future_needs(void *record)
{
	struct query_record *const r = record;
	struct handle_change changed[RAVEN_HANDLE_CHANGES];
	const size_t count = host_handle_types(r->chain, changed);
	((void (*)(VkDevice, const void *, void *))driver_command(r->name))((VkDevice)(uintptr_t)r->handle, r->info, r->answer);
	windows_handle_types(changed, count);
	return 0;
}

static void future_needs(const char *name, VkDevice device, const void *info, const void *chain, VkMemoryRequirements2 *needs)
{
	struct query_record record = {name, (uintptr_t)device, info, chain, needs, VK_SUCCESS};
	linux_call(linux_future_needs, &record);
}

WINAPI void hand_vkGetDeviceImageMemoryRequirements(VkDevice device, const VkDeviceImageMemoryRequirements *info, VkMemoryRequirements2 *needs)
{
	future_needs("vkGetDeviceImageMemoryRequirements", device, info, info->pCreateInfo->pNext, needs);
}

WINAPI void hand_vkGetDeviceImageMemoryRequirementsKHR(VkDevice device, const VkDeviceImageMemoryRequirements *info,
	VkMemoryRequirements2 *needs)
{
	future_needs("vkGetDeviceImageMemoryRequirementsKHR", device, info, info->pCreateInfo->pNext, needs);
}

WINAPI void hand_vkGetDeviceBufferMemoryRequirements(VkDevice device, const VkDeviceBufferMemoryRequirements *info,
	VkMemoryRequirements2 *needs)
{
	future_needs("vkGetDeviceBufferMemoryRequirements", device, info, info->pCreateInfo->pNext, needs);
}

WINAPI void hand_vkGetDeviceBufferMemoryRequirementsKHR(VkDevice device, const VkDeviceBufferMemoryRequirements *info,
	VkMemoryRequirements2 *needs)
{
	future_needs("vkGetDeviceBufferMemoryRequirementsKHR", device, info, info->pCreateInfo->pNext, needs);
}

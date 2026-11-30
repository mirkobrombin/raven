// The extensions a program sees in its own process: the driver's, with the Windows surface in place of the Linux window systems'. The
// library keeps the program's surfaces and swap chains itself, so the driver is never asked for a surface or swap chain extension, and a
// device gets instead the extensions that share a swap chain's images and the waits on them with the runtime, which shows them.
#define _GNU_SOURCE
#include <stdlib.h>
#include <string.h>

#include "graphics/vulkan_inprocess_library.h"

static const VkExtensionProperties own_instance[] = {
	{"VK_KHR_surface", 25},
	{"VK_KHR_win32_surface", 6},
	{"VK_KHR_get_surface_capabilities2", 1},
};

#define COUNT(array) (sizeof (array) / sizeof *(array))

// Instance extensions of the window systems and displays, the library's own and the driver's alike.
static int instance_dropped(const char *name)
{
	return strstr(name, "surface") || strstr(name, "display") || !strcmp(name, "VK_EXT_swapchain_colorspace");
}

struct enumerate_record {
	VkPhysicalDevice device;
	const char *layer;
	uint32_t *count;
	VkExtensionProperties *properties;
	VkResult result;
};

static VkResult driver_list(const struct enumerate_record *r, uint32_t *count, VkExtensionProperties *properties)
{
	return ((PFN_vkEnumerateInstanceExtensionProperties)driver_command("vkEnumerateInstanceExtensionProperties"))(r->layer, count,
		properties);
}

// The driver's list, which can grow between two calls as a layer's can; null with the driver's failure in the record.
static VkExtensionProperties *driver_extensions(struct enumerate_record *r, uint32_t room, uint32_t *count)
{
	VkExtensionProperties *all = 0;
	do {
		free(all);
		all = 0;
		if ((r->result = driver_list(r, count, 0)) != VK_SUCCESS)
			return 0;
		if (!(all = malloc((*count + room) * sizeof *all))) {
			r->result = VK_ERROR_OUT_OF_HOST_MEMORY;
			return 0;
		}
		r->result = driver_list(r, count, all);
	} while (r->result == VK_INCOMPLETE);
	if (r->result != VK_SUCCESS) {
		free(all);
		return 0;
	}
	return all;
}

// The driver's extensions but the dropped ones, then the library's own: the count alone, or as many as fit, VK_INCOMPLETE when some
// did not. A layer's list is the driver's as it is.
static void answer(struct enumerate_record *r, int (*dropped)(const char *), const VkExtensionProperties *own, uint32_t own_count)
{
	if (r->layer) {
		r->result = driver_list(r, r->count, r->properties);
		return;
	}
	uint32_t count = 0, total = 0;
	VkExtensionProperties *const all = driver_extensions(r, own_count, &count);
	if (!all)
		return;
	for (uint32_t index = 0; index < count; ++index)
		if (!dropped(all[index].extensionName))
			all[total++] = all[index];
	memcpy(all + total, own, own_count * sizeof *own);
	total += own_count;
	const uint32_t written = !r->properties ? total : *r->count < total ? *r->count : total;
	if (r->properties)
		memcpy(r->properties, all, written * sizeof *all);
	*r->count = written;
	r->result = written < total ? VK_INCOMPLETE : VK_SUCCESS;
	free(all);
}

static uint64_t linux_instance_extensions(void *record)
{
	answer(record, instance_dropped, own_instance, COUNT(own_instance));
	return 0;
}

WINAPI VkResult hand_vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *count, VkExtensionProperties *properties)
{
	struct enumerate_record record = {0, layer, count, properties, VK_SUCCESS};
	linux_call(linux_instance_extensions, &record);
	return record.result;
}

struct create_record {
	VkPhysicalDevice device;
	const void *info;
	void *made;
	VkResult result;
};

static uint64_t linux_create_instance(void *record)
{
	struct create_record *const r = record;
	VkInstanceCreateInfo info = *(const VkInstanceCreateInfo *)r->info;
	const char **const names = malloc((info.enabledExtensionCount + 1) * sizeof *names);
	if (!names) {
		r->result = VK_ERROR_OUT_OF_HOST_MEMORY;
		return 0;
	}
	uint32_t count = 0;
	for (uint32_t index = 0; index < info.enabledExtensionCount; ++index)
		if (!instance_dropped(info.ppEnabledExtensionNames[index]))
			names[count++] = info.ppEnabledExtensionNames[index];
	info.enabledExtensionCount = count;
	info.ppEnabledExtensionNames = names;
	r->result = ((PFN_vkCreateInstance)driver_command("vkCreateInstance"))(&info, 0, r->made);
	free(names);
	return 0;
}

WINAPI VkResult hand_vkCreateInstance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator, VkInstance *instance)
{
	(void)allocator;
	struct create_record record = {0, info, instance, VK_SUCCESS};
	linux_call(linux_create_instance, &record);
	return record.result;
}

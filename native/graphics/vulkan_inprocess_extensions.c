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

static const VkExtensionProperties own_device[] = {
	{"VK_KHR_swapchain", 70},
};

#define WIN32_MEMORY "VK_KHR_external_memory_win32"

// Device extensions that present through the driver's own swap chains, which the program's never are.
static const char *const presenting[] = {
	"VK_KHR_swapchain", "VK_KHR_swapchain_mutable_format", "VK_EXT_swapchain_maintenance1", "VK_KHR_swapchain_maintenance1",
	"VK_KHR_present_id", "VK_KHR_present_wait", "VK_KHR_present_id2", "VK_KHR_present_wait2", "VK_KHR_incremental_present",
	"VK_GOOGLE_display_timing", "VK_KHR_display_swapchain", "VK_EXT_display_control", "VK_KHR_shared_presentable_image",
	"VK_EXT_hdr_metadata", "VK_EXT_image_compression_control_swapchain", "VK_NV_present_barrier", "VK_EXT_present_timing",
	"VK_EXT_present_mode_fifo_latest_ready", "VK_KHR_present_mode_fifo_latest_ready", "VK_AMD_display_native_hdr", "VK_NV_low_latency2",
};

// Their feature structures, by number: older headers lack some of the names.
static const uint32_t presenting_features[] = {
	1000208000, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT
	1000248000, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR
	1000275000, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR
	1000292000, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_BARRIER_FEATURES_NV
	1000294001, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR
	1000361000, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_MODE_FIFO_LATEST_READY_FEATURES_KHR
	1000437000, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_COMPRESSION_CONTROL_SWAPCHAIN_FEATURES_EXT
	1000479002, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR
	1000480001, // VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_2_FEATURES_KHR
};
// What sharing a swap chain's images and the waits on them with the runtime takes.
static const char *const sharing[] = {
	"VK_KHR_external_memory", "VK_KHR_external_memory_fd", "VK_KHR_external_semaphore", "VK_KHR_external_semaphore_fd",
	"VK_KHR_dedicated_allocation", "VK_KHR_get_memory_requirements2",
};

#define COUNT(array) (sizeof (array) / sizeof *(array))

static int listed(const char *const *names, size_t count, const char *name)
{
	for (size_t index = 0; index < count; ++index)
		if (!strcmp(names[index], name))
			return 1;
	return 0;
}

// Instance extensions of the window systems and displays, the library's own and the driver's alike.
static int instance_dropped(const char *name)
{
	return strstr(name, "surface") || strstr(name, "display") || !strcmp(name, "VK_EXT_swapchain_colorspace");
}

static int device_dropped(const char *name)
{
	return listed(presenting, COUNT(presenting), name);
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
	if (r->device)
		return ((PFN_vkEnumerateDeviceExtensionProperties)driver_command("vkEnumerateDeviceExtensionProperties"))(r->device, r->layer,
			count, properties);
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

// The driver's extensions but the dropped and the unknown ones, then the library's own: the count alone, or as many as fit, VK_INCOMPLETE when some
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
		if (!strcmp(all[index].extensionName, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME))
			// Windows programs share memory by handles (vulkan_inprocess_sharing.c).
			all[total++] = (VkExtensionProperties){WIN32_MEMORY, 1};
		else if (!dropped(all[index].extensionName) && listed(known_extensions, known_extension_count, all[index].extensionName))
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

// Whether the driver offers an extension, of the instance (no device in the record) or of a device.
static int offered(struct enumerate_record *listing, const char *name)
{
	uint32_t count = 0;
	VkExtensionProperties *const all = driver_extensions(listing, 0, &count);
	int found = 0;
	for (uint32_t index = 0; all && index < count && !found; ++index)
		found = !strcmp(all[index].extensionName, name);
	free(all);
	return found;
}

static uint64_t linux_instance_extensions(void *record)
{
	answer(record, instance_dropped, own_instance, COUNT(own_instance));
	return 0;
}

static uint64_t linux_device_extensions(void *record)
{
	answer(record, device_dropped, own_device, COUNT(own_device));
	return 0;
}

WINAPI VkResult hand_vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *count, VkExtensionProperties *properties)
{
	struct enumerate_record record = {0, layer, count, properties, VK_SUCCESS};
	linux_call(linux_instance_extensions, &record);
	return record.result;
}

WINAPI VkResult hand_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice device, const char *layer, uint32_t *count,
	VkExtensionProperties *properties)
{
	struct enumerate_record record = {device, layer, count, properties, VK_SUCCESS};
	linux_call(linux_device_extensions, &record);
	return record.result;
}

struct properties_record {
	const char *name;
	VkPhysicalDevice device;
	VkPhysicalDeviceProperties2 *properties;
};

// Windows drivers name the display adapter a device runs on by a LUID, which Direct3D's layers and NVIDIA's libraries find the device by.
// A driver that names none gets one that starts as the runtime's (gpu_adapter_luid in nt/gpu_share.h) and tells two devices of this PC
// apart. D3DKMT opens its adapter for any LUID.
// TODO: (Reef) Two devices of the same model get the same LUID. Number them when a PC with two needs it.
static void name_adapter(const VkPhysicalDeviceProperties *device, uint8_t luid[VK_LUID_SIZE], uint32_t *nodes, VkBool32 *valid)
{
	if (*valid)
		return;
	const uint32_t name[2] = {0x52415645, device->deviceID};
	memcpy(luid, name, sizeof name);
	*nodes = 1;
	*valid = VK_TRUE;
}

static uint64_t linux_properties(void *record)
{
	const struct properties_record *const r = record;
	((PFN_vkGetPhysicalDeviceProperties2)driver_command(r->name))(r->device, r->properties);
	for (VkBaseOutStructure *link = r->properties->pNext; link; link = link->pNext)
		if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES) {
			VkPhysicalDeviceIDProperties *const ids = (void *)link;
			name_adapter(&r->properties->properties, ids->deviceLUID, &ids->deviceNodeMask, &ids->deviceLUIDValid);
		} else if (link->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES) {
			VkPhysicalDeviceVulkan11Properties *const ids = (void *)link;
			name_adapter(&r->properties->properties, ids->deviceLUID, &ids->deviceNodeMask, &ids->deviceLUIDValid);
		}
	return 0;
}

WINAPI void hand_vkGetPhysicalDeviceProperties2(VkPhysicalDevice device, VkPhysicalDeviceProperties2 *properties)
{
	struct properties_record record = {"vkGetPhysicalDeviceProperties2", device, properties};
	linux_call(linux_properties, &record);
}

WINAPI void hand_vkGetPhysicalDeviceProperties2KHR(VkPhysicalDevice device, VkPhysicalDeviceProperties2 *properties)
{
	struct properties_record record = {"vkGetPhysicalDeviceProperties2KHR", device, properties};
	linux_call(linux_properties, &record);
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
	// VK_KHR_surface stays when the driver has it: the layout swap chain images are presented in (VK_KHR_swapchain, kept on devices
	// below) depends on it, and programs move their images into that layout whatever shows them.
	struct enumerate_record listing = {0, 0, 0, 0, VK_SUCCESS};
	uint32_t count = 0;
	for (uint32_t index = 0; index < info.enabledExtensionCount; ++index) {
		const char *const name = info.ppEnabledExtensionNames[index];
		if (!instance_dropped(name) || (!strcmp(name, VK_KHR_SURFACE_EXTENSION_NAME) && offered(&listing, name)))
			names[count++] = name;
	}
	info.enabledExtensionCount = count;
	info.ppEnabledExtensionNames = names;
	r->result = ((PFN_vkCreateInstance)driver_command("vkCreateInstance"))(&info, 0, r->made);
	free(names);
	return 0;
}

// Takes the feature structures of the presenting extensions out of a chain for the driver's call; `taken` keeps what goes back.
struct taken_link {
	VkBaseOutStructure *previous, *link;
};

static size_t take_presenting_features(VkBaseOutStructure *head, struct taken_link *taken, size_t room)
{
	size_t count = 0;
	for (VkBaseOutStructure *previous = head; previous->pNext && count < room;) {
		VkBaseOutStructure *const link = previous->pNext;
		int found = 0;
		for (size_t index = 0; index < COUNT(presenting_features); ++index)
			found |= (uint32_t)link->sType == presenting_features[index];
		if (!found) {
			previous = link;
			continue;
		}
		taken[count++] = (struct taken_link){previous, link};
		previous->pNext = link->pNext;
	}
	return count;
}

static uint64_t linux_create_device(void *record)
{
	struct create_record *const r = record;
	VkDeviceCreateInfo info = *(const VkDeviceCreateInfo *)r->info;
	struct enumerate_record listing = {r->device, 0, 0, 0, VK_SUCCESS};
	uint32_t offered_count = 0;
	VkExtensionProperties *const offered = driver_extensions(&listing, 0, &offered_count);
	const char **const names = malloc((info.enabledExtensionCount + COUNT(sharing)) * sizeof *names);
	if (!offered || !names) {
		free(offered);
		free(names);
		r->result = listing.result != VK_SUCCESS ? listing.result : VK_ERROR_OUT_OF_HOST_MEMORY;
		return 0;
	}
	// VK_KHR_swapchain stays when the driver has it, for the present layout of images; the swap chains themselves remain the library's.
	uint32_t count = 0;
	for (uint32_t index = 0; index < info.enabledExtensionCount; ++index) {
		const char *const name = info.ppEnabledExtensionNames[index];
		int kept = !device_dropped(name);
		for (uint32_t offer = 0; offer < offered_count && !kept && !strcmp(name, VK_KHR_SWAPCHAIN_EXTENSION_NAME); ++offer)
			kept = !strcmp(offered[offer].extensionName, name);
		if (kept && strcmp(name, WIN32_MEMORY))
			names[count++] = name;
	}
	for (size_t index = 0; index < COUNT(sharing); ++index) {
		int has = listed(names, count, sharing[index]);
		for (uint32_t offer = 0; offer < offered_count && !has; ++offer)
			if (!strcmp(offered[offer].extensionName, sharing[index]))
				names[count++] = sharing[index], has = 1;
	}
	info.enabledExtensionCount = count;
	info.ppEnabledExtensionNames = names;
	// The chain past the copied head is the program's: what is taken out goes back as it was.
	struct taken_link taken[COUNT(presenting_features)];
	const size_t taken_count = take_presenting_features((VkBaseOutStructure *)&info, taken, COUNT(taken));
	r->result = ((PFN_vkCreateDevice)driver_command("vkCreateDevice"))(r->device, &info, 0, r->made);
	if (r->result == VK_SUCCESS) {
		const VkDeviceCreateInfo *const asked = r->info;
		int presents = 0;
		for (uint32_t index = 0; index < asked->enabledExtensionCount; ++index)
			presents |= !strcmp(asked->ppEnabledExtensionNames[index], VK_KHR_SWAPCHAIN_EXTENSION_NAME);
		remember_device(*(VkDevice *)r->made, r->device, info.queueCreateInfoCount ? info.pQueueCreateInfos[0].queueFamilyIndex : 0,
			presents);
	}
	for (size_t index = taken_count; index-- > 0;)
		taken[index].previous->pNext = taken[index].link;
	free(names);
	free(offered);
	return 0;
}

WINAPI VkResult hand_vkCreateInstance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *allocator, VkInstance *instance)
{
	(void)allocator;
	struct create_record record = {0, info, instance, VK_SUCCESS};
	linux_call(linux_create_instance, &record);
	return record.result;
}

WINAPI VkResult hand_vkCreateDevice(VkPhysicalDevice device, const VkDeviceCreateInfo *info, const VkAllocationCallbacks *allocator,
	VkDevice *made)
{
	(void)allocator;
	struct create_record record = {device, info, made, VK_SUCCESS};
	linux_call(linux_create_device, &record);
	return record.result;
}

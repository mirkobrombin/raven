// The program's swap chains, which the library keeps itself. Their images are the device's own, made with memory the runtime takes into a
// device of its own on the same GPU and shows in the window (VulkanPresenter). An image the program presents goes to the runtime through
// the queue family Vulkan calls external, in the transfer source layout, and comes back in the present source layout as the program
// acquires it; until the first present, it is the program's in the present source layout.
#define _GNU_SOURCE
#include <linux/futex.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "graphics/vulkan_inprocess.h"
#include "graphics/vulkan_inprocess_library.h"

#define IMAGES RAVEN_VULKAN_SWAPCHAIN_IMAGES
#define DRIVER(name) ((PFN_##name)driver_command(#name))

struct swapchain {
	VkDevice device;
	// The queue of the first layout change, and of an acquired image that no queue of its family presented.
	VkQueue queue;
	uint32_t family;
	// The program's queue that last presented each image; null for none.
	VkQueue presented[IMAGES];
	// The runtime's number for the swap chain.
	uint64_t shown;
	uint32_t count, next;
	VkImage images[IMAGES];
	VkDeviceMemory memory[IMAGES];
	// Images the program acquired and has not presented, and those the runtime has.
	uint8_t held[IMAGES], given[IMAGES];
	// The images of the last two presents, which the runtime may still read: a present returns once its blit is queued and the blit of
	// the present before the one before it is done. IMAGES for none.
	uint32_t blitting[2], blit_next;
	// With a present queue: the number of the present that last gave each image to the runtime, counting from 1; the image is the
	// program's again once the queue counts that many free.
	uint32_t given_by[IMAGES], given_count;
	// The sync files the queue held as the swap chain was retired, which the runtime no longer takes: the library closes them.
	int32_t queued_fds[RAVEN_VULKAN_RING_ENTRIES];
	// The window no longer has the swap chain's extent: every acquire is out of date, until the program makes a new swap chain.
	uint8_t stale;
	// Made while its window was hidden: out of date once the window is on the screen, as a swap chain of a window Windows had not shown.
	uint8_t hidden;
	VkCommandPool pool;
	VkCommandBuffer give[IMAGES], take[IMAGES];
	// What a present's work signals: a semaphore whose sync file the runtime waits on, or without one a fence the present waits on.
	VkSemaphore finished;
	VkFence done;
	PFN_vkGetSemaphoreFdKHR semaphore_fd;
	// A device that is the processor makes a sync file only once all its work is done, which would keep each frame from starting before
	// the one before it ends. There a thread of the library waits for the fence of each present's work, then queues the present.
	uint8_t software, waiting, closing;
	VkFence drawn[IMAGES];
	pthread_t waiter;
	pthread_mutex_t lock;
	pthread_cond_t changed;
	// The images given to the thread, by the number of their present, and how many it was given and has queued.
	uint32_t order[IMAGES], handed, passed;
	struct raven_vulkan_swapchain door;
};

// The physical device of each device the program made, which a swap chain needs for its memory and the runtime for the GPU, and a queue
// family it made queues of.
struct device {
	VkDevice handle;
	VkPhysicalDevice physical;
	uint32_t family;
	int presents;
};
static struct device devices[64];
static pthread_mutex_t devices_lock = PTHREAD_MUTEX_INITIALIZER;

void remember_device(VkDevice handle, VkPhysicalDevice physical, uint32_t family, int presents)
{
	pthread_mutex_lock(&devices_lock);
	for (size_t index = 0; index < sizeof devices / sizeof *devices; ++index)
		if (!devices[index].handle || devices[index].handle == handle) {
			devices[index] = (struct device){handle, physical, family, presents};
			break;
		}
	pthread_mutex_unlock(&devices_lock);
}

int device_answers(VkDevice handle, const char *name)
{
	static const char *const commands[] = {"vkCreateSwapchainKHR", "vkDestroySwapchainKHR", "vkGetSwapchainImagesKHR",
		"vkAcquireNextImageKHR", "vkAcquireNextImage2KHR", "vkQueuePresentKHR", "vkGetDeviceGroupPresentCapabilitiesKHR",
		"vkGetDeviceGroupSurfacePresentModesKHR"};
	int swapchain = 0;
	for (size_t index = 0; index < sizeof commands / sizeof *commands; ++index)
		swapchain |= !strcmp(commands[index], name);
	if (!swapchain)
		return 1;
	int presents = 0;
	pthread_mutex_lock(&devices_lock);
	for (size_t index = 0; index < sizeof devices / sizeof *devices; ++index)
		if (devices[index].handle == handle)
			presents = devices[index].presents;
	pthread_mutex_unlock(&devices_lock);
	return presents;
}

static VkPhysicalDevice physical_of(VkDevice handle, uint32_t *family)
{
	VkPhysicalDevice physical = 0;
	pthread_mutex_lock(&devices_lock);
	for (size_t index = 0; index < sizeof devices / sizeof *devices && !physical; ++index)
		if (devices[index].handle == handle) {
			physical = devices[index].physical;
			*family = devices[index].family;
		}
	pthread_mutex_unlock(&devices_lock);
	return physical;
}

// Extension commands the loader does not export: the device's own.
static void *device_command(VkDevice device, const char *name)
{
	return (void *)DRIVER(vkGetDeviceProcAddr)(device, name);
}

static uint64_t door(unsigned which, uint64_t first, uint64_t second, uint64_t third)
{
	return ((WINAPI uint64_t (*)(uint64_t, uint64_t, uint64_t))(uintptr_t)vulkan_doors[which])(first, second, third);
}

// A layout change and queue family transfer of a whole color image.
static void transfer(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, uint32_t source, uint32_t target)
{
	const VkImageMemoryBarrier barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT,
		VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, from, to, source, target, image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	DRIVER(vkCmdPipelineBarrier)(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &barrier);
}

static VkResult record(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, uint32_t source, uint32_t target)
{
	const VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT, 0};
	const VkResult result = DRIVER(vkBeginCommandBuffer)(command, &begin);
	if (result != VK_SUCCESS)
		return result;
	transfer(command, image, from, to, source, target);
	return DRIVER(vkEndCommandBuffer)(command);
}

// Runs one batch on a queue, holding its lock.
static VkResult submit(VkQueue queue, const VkSubmitInfo *batch, VkFence fence)
{
	queue_lock(queue);
	const VkResult result = DRIVER(vkQueueSubmit)(queue, 1, batch, fence);
	queue_unlock(queue);
	return result;
}

static void destroy(struct swapchain *s)
{
	VkQueue idle = 0;
	for (uint32_t index = 0; index <= IMAGES; ++index) {
		const VkQueue used = index ? s->presented[index - 1] : s->queue;
		if (!used || used == idle)
			continue;
		queue_lock(used);
		DRIVER(vkQueueWaitIdle)(used);
		queue_unlock(used);
		idle = used;
	}
	if (s->pool)
		DRIVER(vkDestroyCommandPool)(s->device, s->pool, 0);
	if (s->finished)
		DRIVER(vkDestroySemaphore)(s->device, s->finished, 0);
	if (s->done)
		DRIVER(vkDestroyFence)(s->device, s->done, 0);
	for (uint32_t index = 0; index < IMAGES; ++index) {
		if (s->drawn[index])
			DRIVER(vkDestroyFence)(s->device, s->drawn[index], 0);
		if (s->images[index])
			DRIVER(vkDestroyImage)(s->device, s->images[index], 0);
		if (s->memory[index])
			DRIVER(vkFreeMemory)(s->device, s->memory[index], 0);
		if (s->door.fds[index] >= 0)
			close(s->door.fds[index]);
	}
	for (uint32_t index = 0; index < RAVEN_VULKAN_RING_ENTRIES; ++index)
		if (s->queued_fds[index] >= 0)
			close(s->queued_fds[index]);
	pthread_cond_destroy(&s->changed);
	pthread_mutex_destroy(&s->lock);
	free(s);
}

// An image of the swap chain with memory of its own the runtime can take: a dedicated allocation of the first device-local type that fits.
static VkResult make_image(struct swapchain *s, const VkSwapchainCreateInfoKHR *info, const VkPhysicalDeviceMemoryProperties *types,
	uint32_t index)
{
	const VkExternalMemoryImageCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, 0,
		VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	const VkImageCreateInfo image = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external, 0, VK_IMAGE_TYPE_2D, info->imageFormat,
		{info->imageExtent.width, info->imageExtent.height, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT,
		s->door.linear ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL, s->door.usage, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED};
	VkResult result = DRIVER(vkCreateImage)(s->device, &image, 0, &s->images[index]);
	if (result != VK_SUCCESS)
		return result;
	VkMemoryDedicatedRequirements wants = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS, 0, 0, 0};
	VkMemoryRequirements2 all = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &wants, {0}};
	const VkImageMemoryRequirementsInfo2 asked = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, 0, s->images[index]};
	DRIVER(vkGetImageMemoryRequirements2)(s->device, &asked, &all);
	const VkMemoryRequirements needs = all.memoryRequirements;
	uint32_t type = types->memoryTypeCount;
	for (uint32_t candidate = 0; candidate < types->memoryTypeCount; ++candidate)
		if (needs.memoryTypeBits & (1u << candidate) && (type == types->memoryTypeCount ||
			types->memoryTypes[candidate].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
			type = candidate;
			if (types->memoryTypes[candidate].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
				break;
		}
	if (type == types->memoryTypeCount || (index && (type != s->door.memory_type || wants.requiresDedicatedAllocation != s->door.dedicated)))
		return VK_ERROR_OUT_OF_DEVICE_MEMORY;
	// Dedicated only where the driver asks: a program may bind another image to a swap chain image's memory.
	const VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, 0, s->images[index], 0};
	const VkExportMemoryAllocateInfo export = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
		wants.requiresDedicatedAllocation ? &dedicated : 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	const VkMemoryAllocateInfo allocate = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &export, needs.size, type};
	if ((result = DRIVER(vkAllocateMemory)(s->device, &allocate, 0, &s->memory[index])) != VK_SUCCESS ||
		(result = DRIVER(vkBindImageMemory)(s->device, s->images[index], s->memory[index], 0)) != VK_SUCCESS)
		return result;
	const PFN_vkGetMemoryFdKHR memory_fd = device_command(s->device, "vkGetMemoryFdKHR");
	const VkMemoryGetFdInfoKHR get = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, 0, s->memory[index], VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	if (!memory_fd || (result = memory_fd(s->device, &get, &s->door.fds[index])) != VK_SUCCESS)
		return result != VK_SUCCESS ? result : VK_ERROR_EXTENSION_NOT_PRESENT;
	s->door.memory_type = type;
	s->door.dedicated = wants.requiresDedicatedAllocation;
	s->door.sizes[index] = needs.size;
	return VK_SUCCESS;
}

// The commands that hand each image to the runtime and take it back, and the first change of every image to the present source layout.
static VkResult make_commands(struct swapchain *s)
{
	const VkCommandPoolCreateInfo pool = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, 0, s->family};
	VkResult result = DRIVER(vkCreateCommandPool)(s->device, &pool, 0, &s->pool);
	VkCommandBuffer first = 0;
	const VkCommandBufferAllocateInfo allocate = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, s->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		s->count};
	const VkCommandBufferAllocateInfo one = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, s->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	if (result != VK_SUCCESS || (result = DRIVER(vkAllocateCommandBuffers)(s->device, &allocate, s->give)) != VK_SUCCESS ||
		(result = DRIVER(vkAllocateCommandBuffers)(s->device, &allocate, s->take)) != VK_SUCCESS ||
		(result = DRIVER(vkAllocateCommandBuffers)(s->device, &one, &first)) != VK_SUCCESS)
		return result;
	for (uint32_t index = 0; index < s->count; ++index)
		if ((result = record(s->give[index], s->images[index], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				s->family, VK_QUEUE_FAMILY_EXTERNAL)) != VK_SUCCESS ||
			(result = record(s->take[index], s->images[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
				VK_QUEUE_FAMILY_EXTERNAL, s->family)) != VK_SUCCESS)
			return result;
	const VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, 0};
	if ((result = DRIVER(vkBeginCommandBuffer)(first, &begin)) != VK_SUCCESS)
		return result;
	for (uint32_t index = 0; index < s->count; ++index)
		transfer(first, s->images[index], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_QUEUE_FAMILY_IGNORED,
			VK_QUEUE_FAMILY_IGNORED);
	const VkSubmitInfo batch = {VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &first, 0, 0};
	if ((result = DRIVER(vkEndCommandBuffer)(first)) != VK_SUCCESS || (result = submit(s->queue, &batch, s->done)) != VK_SUCCESS ||
		(result = DRIVER(vkWaitForFences)(s->device, 1, &s->done, VK_TRUE, UINT64_MAX)) != VK_SUCCESS)
		return result;
	return DRIVER(vkResetFences)(s->device, 1, &s->done);
}

// What a present's work signals: a semaphore whose sync file can be had, when the device has them, and a fence in any case; a fence for
// each image where the device is the processor.
static VkResult make_signals(struct swapchain *s, VkPhysicalDevice physical)
{
	const VkFenceCreateInfo fence = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, 0, 0};
	VkResult result = DRIVER(vkCreateFence)(s->device, &fence, 0, &s->done);
	for (uint32_t index = 0; s->software && index < s->count && result == VK_SUCCESS; ++index)
		result = DRIVER(vkCreateFence)(s->device, &fence, 0, &s->drawn[index]);
	if (result != VK_SUCCESS || s->software)
		return result;
	const VkPhysicalDeviceExternalSemaphoreInfo asked = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO, 0,
		VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
	VkExternalSemaphoreProperties offered = {VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES, 0, 0, 0, 0};
	DRIVER(vkGetPhysicalDeviceExternalSemaphoreProperties)(physical, &asked, &offered);
	s->semaphore_fd = device_command(s->device, "vkGetSemaphoreFdKHR");
	if (!s->semaphore_fd || !(offered.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT))
		return VK_SUCCESS;
	const VkExportSemaphoreCreateInfo export = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, 0, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
	const VkSemaphoreCreateInfo semaphore = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &export, 0};
	return DRIVER(vkCreateSemaphore)(s->device, &semaphore, 0, &s->finished);
}

struct create_record {
	VkDevice device;
	const VkSwapchainCreateInfoKHR *info;
	// Whether the window's screen takes pixels with red first as they are, which a Wayland compositor's does.
	uint64_t red_first;
	struct swapchain *made;
	VkResult result;
};

// Whether the window's screen can show the images from their memory: 32-bit colours of a device that is the processor and draws linear
// images as well as others, for a program that does not wait for the display.
static int shown_in_place(VkPhysicalDevice physical, const VkSwapchainCreateInfoKHR *info)
{
	const VkFormat format = info->imageFormat;
	if ((info->presentMode != VK_PRESENT_MODE_IMMEDIATE_KHR && info->presentMode != VK_PRESENT_MODE_MAILBOX_KHR) ||
		(format != VK_FORMAT_B8G8R8A8_UNORM && format != VK_FORMAT_B8G8R8A8_SRGB && format != VK_FORMAT_R8G8B8A8_UNORM &&
			format != VK_FORMAT_R8G8B8A8_SRGB))
		return 0;
	VkFormatProperties features;
	DRIVER(vkGetPhysicalDeviceFormatProperties)(physical, format, &features);
	return !(features.optimalTilingFeatures & ~features.linearTilingFeatures);
}

static uint64_t linux_create_swapchain(void *record)
{
	struct create_record *const r = record;
	const VkSwapchainCreateInfoKHR *const info = r->info;
	uint32_t made_family = 0;
	const VkPhysicalDevice physical = physical_of(r->device, &made_family);
	struct swapchain *const s = calloc(1, sizeof *s);
	if (!s || !physical) {
		free(s);
		r->result = !s ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_ERROR_INITIALIZATION_FAILED;
		return 0;
	}
	s->device = r->device;
	pthread_mutex_init(&s->lock, 0);
	pthread_cond_init(&s->changed, 0);
	memset(s->door.fds, -1, sizeof s->door.fds);
	memset(s->queued_fds, -1, sizeof s->queued_fds);
	s->door.window = surface_window(info->surface);
	s->door.process = getpid();
	s->door.format = info->imageFormat;
	s->door.width = info->imageExtent.width;
	s->door.height = info->imageExtent.height;
	s->door.usage = info->imageUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	s->door.present_mode = info->presentMode;
	s->count = info->minImageCount < 2 ? 2 : info->minImageCount > IMAGES ? IMAGES : info->minImageCount;
	s->blitting[0] = s->blitting[1] = IMAGES;
	// A program may make its swap chain before it gets a queue: the library takes the first of a family the device made.
	s->queue = device_queue(r->device, &s->family);
	if (!s->queue) {
		s->family = made_family;
		DRIVER(vkGetDeviceQueue)(r->device, s->family, 0, &s->queue);
		remember_queue(r->device, s->family, s->queue);
	}
	VkPhysicalDeviceIDProperties ids = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, 0, {0}, {0}, {0}, 0, 0};
	VkPhysicalDeviceProperties2 properties = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &ids, {0}};
	DRIVER(vkGetPhysicalDeviceProperties2)(physical, &properties);
	s->software = properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
	s->door.linear = s->software && r->red_first && shown_in_place(physical, info);
	// The compositor may hold the image it shows and the one before it, and the program holds one or two.
	if (s->door.linear && s->count < 5)
		s->count = 5;
	s->door.count = s->count;
	memcpy(s->door.device_uuid, ids.deviceUUID, sizeof ids.deviceUUID);
	memcpy(s->door.driver_uuid, ids.driverUUID, sizeof ids.driverUUID);
	VkPhysicalDeviceMemoryProperties types;
	DRIVER(vkGetPhysicalDeviceMemoryProperties)(physical, &types);
	r->result = s->queue ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
	for (uint32_t index = 0; index < s->count && r->result == VK_SUCCESS; ++index)
		r->result = make_image(s, info, &types, index);
	if (r->result == VK_SUCCESS)
		r->result = make_signals(s, physical);
	if (r->result == VK_SUCCESS)
		r->result = make_commands(s);
	if (r->result != VK_SUCCESS) {
			destroy(s);
		return 0;
	}
	r->made = s;
	return 0;
}

// The runtime has taken the images' memory: the guest's descriptors go.
static uint64_t linux_close_descriptors(void *record)
{
	struct swapchain *const s = record;
	for (uint32_t index = 0; index < IMAGES; ++index)
		if (s->door.fds[index] >= 0) {
			close(s->door.fds[index]);
			s->door.fds[index] = -1;
		}
	return 0;
}

// Ends the thread that waits for the presents' work, once it has queued them all.
static uint64_t linux_stop_waiter(void *record)
{
	struct swapchain *const s = record;
	if (!s->waiting)
		return 0;
	pthread_mutex_lock(&s->lock);
	s->closing = 1;
	pthread_cond_signal(&s->changed);
	pthread_mutex_unlock(&s->lock);
	pthread_join(s->waiter, 0);
	s->waiting = 0;
	return 0;
}

static uint64_t linux_destroy_swapchain(void *record)
{
	destroy(record);
	return 0;
}

WINAPI VkResult hand_vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *allocator,
	VkSwapchainKHR *made)
{
	(void)allocator;
	struct create_record record = {device, info, door(RAVEN_VULKAN_DOOR_RGBA, surface_window(info->surface), 0, 0), 0, VK_SUCCESS};
	linux_call(linux_create_swapchain, &record);
	if (record.result != VK_SUCCESS)
		return record.result;
	struct swapchain *const s = record.made;
	s->shown = door(RAVEN_VULKAN_DOOR_SWAPCHAIN, (uint64_t)(uintptr_t)&s->door, 0, 0);
	s->hidden = !door(RAVEN_VULKAN_DOOR_SHOWN, s->door.window, 0, 0);
	linux_call(linux_close_descriptors, s);
	if (!s->shown) {
		linux_call(linux_destroy_swapchain, s);
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	*made = (VkSwapchainKHR)(uintptr_t)s;
	return VK_SUCCESS;
}

WINAPI void hand_vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR handle, const VkAllocationCallbacks *allocator)
{
	(void)device;
	(void)allocator;
	struct swapchain *const s = (struct swapchain *)(uintptr_t)handle;
	if (!s)
		return;
	linux_call(linux_stop_waiter, s);
	// The queue's place may serve another swap chain once this one is retired.
	const struct raven_vulkan_ring *const ring = (const struct raven_vulkan_ring *)(uintptr_t)s->door.ring;
	for (uint32_t index = 0; ring && index < RAVEN_VULKAN_RING_ENTRIES; ++index)
		s->queued_fds[index] = ring->entries[index].fd;
	door(RAVEN_VULKAN_DOOR_RETIRE, s->shown, 0, 0);
	linux_call(linux_destroy_swapchain, s);
}

WINAPI VkResult hand_vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR handle, uint32_t *count, VkImage *images)
{
	(void)device;
	const struct swapchain *const s = (const struct swapchain *)(uintptr_t)handle;
	if (!images) {
		*count = s->count;
		return VK_SUCCESS;
	}
	const uint32_t written = *count < s->count ? *count : s->count;
	for (uint32_t index = 0; index < written; ++index)
		images[index] = s->images[index];
	*count = written;
	return written < s->count ? VK_INCOMPLETE : VK_SUCCESS;
}

static int blitting(const struct swapchain *s, uint32_t image)
{
	return s->blitting[0] == image || s->blitting[1] == image;
}

// With a present queue, the next image the program does not hold and the runtime no longer reads, waiting for the runtime to free one up
// to the timeout; s->count for none.
static uint32_t queued_image(struct swapchain *s, struct raven_vulkan_ring *ring, uint64_t timeout)
{
	struct timespec now, left;
	clock_gettime(CLOCK_MONOTONIC, &now);
	const uint64_t start = (uint64_t)now.tv_sec * 1000000000 + (uint64_t)now.tv_nsec;
	for (;;) {
		const uint32_t freed = __atomic_load_n(&ring->free, __ATOMIC_ACQUIRE);
		for (uint32_t step = 0; step < s->count; ++step) {
			const uint32_t image = (s->next + step) % s->count;
			if (!s->held[image] && (int32_t)(s->given_by[image] - freed) <= 0)
				return image;
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
		const uint64_t spent = (uint64_t)now.tv_sec * 1000000000 + (uint64_t)now.tv_nsec - start;
		if (spent >= timeout)
			return s->count;
		left.tv_sec = (time_t)((timeout - spent) / 1000000000);
		left.tv_nsec = (long)((timeout - spent) % 1000000000);
		syscall(SYS_futex, &ring->free, FUTEX_WAIT, freed, timeout == UINT64_MAX ? 0 : &left, 0, 0);
	}
}

struct acquire_record {
	struct swapchain *swapchain;
	uint64_t timeout;
	VkSemaphore semaphore;
	VkFence fence;
	uint32_t *index;
	VkResult result;
};

// The next image the program does not hold. Images come back from the runtime as a present returns, so with every image held none comes
// back while the program waits: it is told at once.
static uint64_t linux_acquire(void *record)
{
	struct acquire_record *const r = record;
	struct swapchain *const s = r->swapchain;
	uint32_t image = s->count;
	struct raven_vulkan_ring *const ring = (struct raven_vulkan_ring *)(uintptr_t)s->door.ring;
	if (ring) {
		if (__atomic_exchange_n(&ring->result, 0, __ATOMIC_ACQ_REL) == VK_ERROR_OUT_OF_DATE_KHR)
			s->stale = 1;
		image = queued_image(s, ring, r->timeout);
	} else
		for (uint32_t step = 0; step < s->count && image == s->count; ++step)
			if (!s->held[(s->next + step) % s->count] && !blitting(s, (s->next + step) % s->count))
				image = (s->next + step) % s->count;
	if (s->stale) {
		r->result = VK_ERROR_OUT_OF_DATE_KHR;
		return 0;
	}
	if (image == s->count) {
		r->result = r->timeout ? VK_TIMEOUT : VK_NOT_READY;
		return 0;
	}
	// The semaphore and fence the program waits on, and the image back from the runtime. The batch goes to the queue that presented the
	// image, where that queue can run the library's commands. There it follows the present's own batch: the runtime frees the image of a
	// frame it does not show while that batch still waits. The semaphore orders the work on any other queue, which starts about 1 ms
	// late for it with NVIDIA's driver.
	const uint32_t commands = s->given[image] ? 1 : 0;
	const VkQueue queue = queue_family(s->presented[image]) == s->family ? s->presented[image] : s->queue;
	const VkSubmitInfo batch = {VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, commands, &s->take[image], r->semaphore ? 1 : 0, &r->semaphore};
	if ((r->result = submit(queue, &batch, r->fence)) != VK_SUCCESS)
		return 0;
	s->held[image] = 1;
	s->given[image] = 0;
	s->next = (image + 1) % s->count;
	*r->index = image;
	return 0;
}

WINAPI VkResult hand_vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR handle, uint64_t timeout, VkSemaphore semaphore, VkFence fence,
	uint32_t *index)
{
	(void)device;
	struct swapchain *const s = (struct swapchain *)(uintptr_t)handle;
	// Only a swap chain made hidden, or over a window another process owns, asks the runtime on each acquire.
	if (s->hidden && door(RAVEN_VULKAN_DOOR_SHOWN, s->door.window, 0, 0)) {
		s->hidden = 0;
		s->stale = 1;
	}
	if (s->door.foreign) {
		const uint64_t extent = door(RAVEN_VULKAN_DOOR_EXTENT, s->door.window, 0, 0);
		if (extent == ~(uint64_t)0)
			return VK_ERROR_SURFACE_LOST_KHR;
		if ((uint32_t)extent != s->door.width || (uint32_t)(extent >> 32) != s->door.height)
			s->stale = 1;
	}
	// Only the image the runtime may still read is free: it comes back once the runtime is done with it.
	uint32_t free = 0;
	for (uint32_t image = 0; image < s->count; ++image)
		free += !s->held[image] && !blitting(s, image);
	if (!s->door.ring && !free && (s->blitting[0] < s->count || s->blitting[1] < s->count)) {
		door(RAVEN_VULKAN_DOOR_PRESENT, s->shown, RAVEN_VULKAN_SETTLE, (uint64_t)(int64_t)-1);
		s->blitting[0] = s->blitting[1] = IMAGES;
	}
	struct acquire_record record = {s, timeout, semaphore, fence, index, VK_SUCCESS};
	linux_call(linux_acquire, &record);
	return record.result;
}

WINAPI VkResult hand_vkAcquireNextImage2KHR(VkDevice device, const VkAcquireNextImageInfoKHR *info, uint32_t *index)
{
	return hand_vkAcquireNextImageKHR(device, info->swapchain, info->timeout, info->semaphore, info->fence, index);
}

struct give_record {
	VkQueue queue;
	struct swapchain *swapchain;
	uint32_t image;
	const VkPresentInfoKHR *waits;
	int fd;
	VkResult result;
	// Whether the present went into the swap chain's queue instead of through the door.
	int queued;
};

// Queues a present for the runtime and wakes it. The sync file stays open until the entry is used again, when the runtime has long taken
// its copy; the result of a present the runtime could not show comes with a later one.
static void queue_present(struct swapchain *s, struct raven_vulkan_ring *ring, uint32_t image, int fd)
{
	const uint32_t queued = ring->queued;
	__typeof__(ring->entries[0]) *const entry = &ring->entries[queued % RAVEN_VULKAN_RING_ENTRIES];
	if (entry->fd >= 0)
		close(entry->fd);
	entry->image = image;
	entry->fd = fd;
	__atomic_store_n(&ring->queued, queued + 1, __ATOMIC_RELEASE);
	uint32_t *const bell = (uint32_t *)(uintptr_t)s->door.bell;
	__atomic_add_fetch(bell, 1, __ATOMIC_RELEASE);
	syscall(SYS_futex, bell, FUTEX_WAKE, 1, 0, 0, 0);
}

// The thread that queues each present of a device that is the processor once its work is done.
static void *wait_for_work(void *context)
{
	struct swapchain *const s = context;
	pthread_mutex_lock(&s->lock);
	for (;;) {
		while (s->passed == s->handed && !s->closing)
			pthread_cond_wait(&s->changed, &s->lock);
		if (s->passed == s->handed)
			break;
		const uint32_t image = s->order[s->passed % IMAGES];
		pthread_mutex_unlock(&s->lock);
		DRIVER(vkWaitForFences)(s->device, 1, &s->drawn[image], VK_TRUE, UINT64_MAX);
		DRIVER(vkResetFences)(s->device, 1, &s->drawn[image]);
		queue_present(s, (struct raven_vulkan_ring *)(uintptr_t)s->door.ring, image, -1);
		pthread_mutex_lock(&s->lock);
		++s->passed;
	}
	pthread_mutex_unlock(&s->lock);
	return 0;
}

// Hands a presented image to the runtime once the work the present waits for is done: the sync file of a semaphore its batch signals, or
// without one the image after the batch's fence.
static uint64_t linux_give(void *record)
{
	struct give_record *const r = record;
	struct swapchain *const s = r->swapchain;
	const uint32_t waits = r->waits ? r->waits->waitSemaphoreCount : 0;
	VkPipelineStageFlags stages[16];
	for (uint32_t index = 0; index < waits && index < 16; ++index)
		stages[index] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	const VkSubmitInfo batch = {VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, waits, waits ? r->waits->pWaitSemaphores : 0, stages, 1,
		&s->give[r->image], s->finished ? 1 : 0, &s->finished};
	struct raven_vulkan_ring *const ring = (struct raven_vulkan_ring *)(uintptr_t)s->door.ring;
	if (s->software && ring && !s->waiting)
		s->waiting = !pthread_create(&s->waiter, 0, wait_for_work, s);
	r->fd = -1;
	if (waits > 16) {
		r->result = VK_ERROR_OUT_OF_HOST_MEMORY;
		return 0;
	}
	if ((r->result = submit(r->queue, &batch, s->waiting ? s->drawn[r->image] : s->finished ? 0 : s->done)) != VK_SUCCESS)
		return 0;
	s->presented[r->image] = r->queue;
	if (s->finished) {
		const VkSemaphoreGetFdInfoKHR get = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, 0, s->finished,
			VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
		r->result = s->semaphore_fd(s->device, &get, &r->fd);
	} else if (!s->waiting && (r->result = DRIVER(vkWaitForFences)(s->device, 1, &s->done, VK_TRUE, UINT64_MAX)) == VK_SUCCESS)
		r->result = DRIVER(vkResetFences)(s->device, 1, &s->done);
	s->held[r->image] = 0;
	s->given[r->image] = 1;
	if (!ring || r->result != VK_SUCCESS)
		return 0;
	s->given_by[r->image] = ++s->given_count;
	if (s->waiting) {
		pthread_mutex_lock(&s->lock);
		s->order[s->handed++ % IMAGES] = r->image;
		pthread_cond_signal(&s->changed);
		pthread_mutex_unlock(&s->lock);
	} else
		queue_present(s, ring, r->image, r->fd);
	r->fd = -1;
	r->result = __atomic_exchange_n(&ring->result, 0, __ATOMIC_ACQ_REL);
	r->queued = 1;
	return 0;
}

static uint64_t linux_close(void *record)
{
	close(((struct give_record *)record)->fd);
	return 0;
}

WINAPI VkResult hand_vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *info)
{
	VkResult worst = VK_SUCCESS;
	for (uint32_t index = 0; index < info->swapchainCount; ++index) {
		struct swapchain *const s = (struct swapchain *)(uintptr_t)info->pSwapchains[index];
		struct give_record record = {queue, s, info->pImageIndices[index], index ? 0 : info, -1, VK_SUCCESS, 0};
		linux_call(linux_give, &record);
		VkResult result = record.result;
		if (result == VK_SUCCESS && !record.queued) {
			result = (VkResult)door(RAVEN_VULKAN_DOOR_PRESENT, s->shown, record.image, (uint64_t)(int64_t)record.fd);
			s->blitting[s->blit_next] = record.image;
			s->blit_next ^= 1;
		}
		if (record.fd >= 0)
			linux_call(linux_close, &record);
		if (result == VK_ERROR_OUT_OF_DATE_KHR)
			s->stale = 1;
		if (info->pResults)
			info->pResults[index] = result;
		if (result < 0 ? worst >= 0 || result < worst : worst == VK_SUCCESS)
			worst = result;
	}
	return worst;
}

WINAPI VkResult hand_vkGetDeviceGroupPresentCapabilitiesKHR(VkDevice device, VkDeviceGroupPresentCapabilitiesKHR *capabilities)
{
	(void)device;
	memset(capabilities->presentMask, 0, sizeof capabilities->presentMask);
	capabilities->presentMask[0] = 1;
	capabilities->modes = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
	return VK_SUCCESS;
}

// Takes the first structure of a type out of a chain past its head for the driver's call; what goes back is where it was.
static VkBaseOutStructure *take_link(void *head, VkStructureType type, VkBaseOutStructure **previous)
{
	for (VkBaseOutStructure *at = head; at->pNext; at = at->pNext)
		if (at->pNext->sType == type) {
			VkBaseOutStructure *const link = at->pNext;
			at->pNext = link->pNext;
			*previous = at;
			return link;
		}
	return 0;
}

struct image_record {
	VkDevice device;
	const void *info;
	uint32_t count;
	VkImage *made;
	VkResult result;
};

// An image made over a swap chain is bound to the memory of one of its images, which the runtime can take: it gets the same external
// memory.
static uint64_t linux_create_image(void *record)
{
	struct image_record *const r = record;
	VkImageCreateInfo info = *(const VkImageCreateInfo *)r->info;
	VkBaseOutStructure *previous = 0;
	VkBaseOutStructure *const over = take_link(&info, VK_STRUCTURE_TYPE_IMAGE_SWAPCHAIN_CREATE_INFO_KHR, &previous);
	VkExternalMemoryImageCreateInfo external = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, info.pNext,
		VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	const struct swapchain *const shared = over ? (const struct swapchain *)(uintptr_t)((const VkImageSwapchainCreateInfoKHR *)over)->swapchain : 0;
	if (shared) {
		info.pNext = &external;
		if (shared->door.linear)
			info.tiling = VK_IMAGE_TILING_LINEAR;
	}
	struct handle_change changed[RAVEN_HANDLE_CHANGES];
	const size_t count = host_handle_types(info.pNext, changed);
	r->result = DRIVER(vkCreateImage)(r->device, &info, 0, r->made);
	windows_handle_types(changed, count);
	if (over)
		previous->pNext = over;
	return 0;
}

// Binding to a swap chain image binds to its memory.
static uint64_t linux_bind_images(void *record)
{
	struct image_record *const r = record;
	const VkBindImageMemoryInfo *const infos = r->info;
	int over = 0;
	for (uint32_t index = 0; index < r->count && !over; ++index)
		for (const VkBaseInStructure *at = infos[index].pNext; at && !over; at = at->pNext)
			over = at->sType == VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_SWAPCHAIN_INFO_KHR;
	if (!over) {
		r->result = DRIVER(vkBindImageMemory2)(r->device, r->count, infos);
		return 0;
	}
	VkBindImageMemoryInfo *const copies = malloc(r->count * sizeof *copies);
	VkBaseOutStructure **const taken = calloc(r->count * 2, sizeof *taken);
	if (!copies || !taken) {
		free(copies);
		free(taken);
		r->result = VK_ERROR_OUT_OF_HOST_MEMORY;
		return 0;
	}
	memcpy(copies, infos, r->count * sizeof *copies);
	r->result = VK_SUCCESS;
	for (uint32_t index = 0; index < r->count; ++index) {
		VkBaseOutStructure *const link = take_link(&copies[index], VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_SWAPCHAIN_INFO_KHR, &taken[index * 2]);
		taken[index * 2 + 1] = link;
		if (!link)
			continue;
		const VkBindImageMemorySwapchainInfoKHR *const bind = (const void *)link;
		const struct swapchain *const s = (const struct swapchain *)(uintptr_t)bind->swapchain;
		if (!s || bind->imageIndex >= s->count)
			r->result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
		else {
			copies[index].memory = s->memory[bind->imageIndex];
			copies[index].memoryOffset = 0;
		}
	}
	if (r->result == VK_SUCCESS)
		r->result = DRIVER(vkBindImageMemory2)(r->device, r->count, copies);
	for (uint32_t index = r->count; index-- > 0;)
		if (taken[index * 2 + 1])
			taken[index * 2]->pNext = taken[index * 2 + 1];
	free(taken);
	free(copies);
	return 0;
}

WINAPI VkResult hand_vkCreateImage(VkDevice device, const VkImageCreateInfo *info, const VkAllocationCallbacks *allocator, VkImage *made)
{
	(void)allocator;
	struct image_record record = {device, info, 1, made, VK_SUCCESS};
	linux_call(linux_create_image, &record);
	return record.result;
}

WINAPI VkResult hand_vkBindImageMemory2(VkDevice device, uint32_t count, const VkBindImageMemoryInfo *infos)
{
	struct image_record record = {device, infos, count, 0, VK_SUCCESS};
	linux_call(linux_bind_images, &record);
	return record.result;
}

WINAPI VkResult hand_vkBindImageMemory2KHR(VkDevice device, uint32_t count, const VkBindImageMemoryInfo *infos)
{
	return hand_vkBindImageMemory2(device, count, infos);
}

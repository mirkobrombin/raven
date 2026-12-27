// The program's Windows surfaces, which the library keeps itself: a surface is the window it shows, whose client area the runtime
// answers for through a door. Every queue family presents, as the runtime shows what any queue hands it.
#define _GNU_SOURCE
#include <string.h>

#include "graphics/vulkan_inprocess.h"
#include "graphics/vulkan_inprocess_library.h"

struct surface {
	uint64_t window;
};

// VkWin32SurfaceCreateInfoKHR, whose header needs Windows' own.
struct win32_surface_info {
	VkStructureType sType;
	const void *pNext;
	VkFlags flags;
	uint64_t instance, window;
};

// The formats with red first are there where the window's screen takes them: a program that draws in one, as most Direct3D ones do, then
// presents without its pixels being converted.
static const VkSurfaceFormatKHR formats[] = {
	{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
	{VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
	{VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
	{VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
};
static const VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR};

#define COUNT(array) (sizeof (array) / sizeof *(array))

// The client area of the surface's window as width | height << 32; all ones once the window is gone.
static uint64_t extent_of(uint64_t window)
{
	return ((WINAPI uint64_t (*)(uint64_t))(uintptr_t)vulkan_doors[RAVEN_VULKAN_DOOR_EXTENT])(window);
}

uint64_t surface_window(VkSurfaceKHR handle)
{
	return ((const struct surface *)(uintptr_t)handle)->window;
}

static uint32_t format_count(VkSurfaceKHR handle)
{
	return handle && ((WINAPI uint64_t (*)(uint64_t))(uintptr_t)vulkan_doors[RAVEN_VULKAN_DOOR_RGBA])(surface_window(handle)) ?
		COUNT(formats) : 2;
}

static WINAPI VkResult create_win32_surface(VkInstance instance, const struct win32_surface_info *info, const VkAllocationCallbacks *allocator,
	VkSurfaceKHR *made)
{
	(void)instance;
	(void)allocator;
	if (extent_of(info->window) == ~(uint64_t)0)
		return VK_ERROR_INITIALIZATION_FAILED;
	struct surface *const surface = linux_allocate(sizeof *surface);
	if (!surface)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	surface->window = info->window;
	*made = (VkSurfaceKHR)(uintptr_t)surface;
	return VK_SUCCESS;
}

static WINAPI VkBool32 win32_presentation_support(VkPhysicalDevice device, uint32_t family)
{
	(void)device;
	(void)family;
	return VK_TRUE;
}

WINAPI void hand_vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *allocator)
{
	(void)instance;
	(void)allocator;
	if (surface)
		linux_free((void *)(uintptr_t)surface);
}

WINAPI VkResult hand_vkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice device, uint32_t family, VkSurfaceKHR surface, VkBool32 *supported)
{
	(void)device;
	(void)family;
	(void)surface;
	*supported = VK_TRUE;
	return VK_SUCCESS;
}

// As a Windows driver answers: the window's client area is the one extent a swap chain may have.
WINAPI VkResult hand_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice device, VkSurfaceKHR handle, VkSurfaceCapabilitiesKHR *result)
{
	(void)device;
	const uint64_t extent = extent_of(((const struct surface *)(uintptr_t)handle)->window);
	if (extent == ~(uint64_t)0)
		return VK_ERROR_SURFACE_LOST_KHR;
	memset(result, 0, sizeof *result);
	result->minImageCount = 2;
	result->maxImageCount = 8;
	result->currentExtent = result->minImageExtent = result->maxImageExtent = (VkExtent2D){(uint32_t)extent, (uint32_t)(extent >> 32)};
	result->maxImageArrayLayers = 1;
	result->supportedTransforms = result->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	result->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	result->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
		VK_IMAGE_USAGE_SAMPLED_BIT;
	return VK_SUCCESS;
}

WINAPI VkResult hand_vkGetPhysicalDeviceSurfaceCapabilities2KHR(VkPhysicalDevice device, const VkPhysicalDeviceSurfaceInfo2KHR *info,
	VkSurfaceCapabilities2KHR *result)
{
	return hand_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device, info->surface, &result->surfaceCapabilities);
}

// The count alone, or as many as fit and VK_INCOMPLETE when some did not.
static VkResult listing(uint32_t total, uint32_t *count, int filled)
{
	if (!filled || *count >= total) {
		*count = total;
		return VK_SUCCESS;
	}
	return VK_INCOMPLETE;
}

WINAPI VkResult hand_vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice device, VkSurfaceKHR surface, uint32_t *count,
	VkSurfaceFormatKHR *result)
{
	(void)device;
	const uint32_t offered = format_count(surface);
	for (uint32_t index = 0; result && index < *count && index < offered; ++index)
		result[index] = formats[index];
	return listing(offered, count, result != 0);
}

WINAPI VkResult hand_vkGetPhysicalDeviceSurfaceFormats2KHR(VkPhysicalDevice device, const VkPhysicalDeviceSurfaceInfo2KHR *info,
	uint32_t *count, VkSurfaceFormat2KHR *result)
{
	(void)device;
	const uint32_t offered = format_count(info->surface);
	for (uint32_t index = 0; result && index < *count && index < offered; ++index)
		result[index].surfaceFormat = formats[index];
	return listing(offered, count, result != 0);
}

WINAPI VkResult hand_vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice device, VkSurfaceKHR surface, uint32_t *count,
	VkPresentModeKHR *result)
{
	(void)device;
	(void)surface;
	for (uint32_t index = 0; result && index < *count && index < COUNT(modes); ++index)
		result[index] = modes[index];
	return listing(COUNT(modes), count, result != 0);
}

WINAPI VkResult hand_vkGetPhysicalDevicePresentRectanglesKHR(VkPhysicalDevice device, VkSurfaceKHR handle, uint32_t *count, VkRect2D *result)
{
	(void)device;
	const uint64_t extent = extent_of(((const struct surface *)(uintptr_t)handle)->window);
	if (extent == ~(uint64_t)0)
		return VK_ERROR_SURFACE_LOST_KHR;
	if (result && *count)
		result[0] = (VkRect2D){{0, 0}, {(uint32_t)extent, (uint32_t)(extent >> 32)}};
	return listing(1, count, result != 0);
}

WINAPI VkResult hand_vkGetDeviceGroupSurfacePresentModesKHR(VkDevice device, VkSurfaceKHR surface, VkDeviceGroupPresentModeFlagsKHR *result)
{
	(void)device;
	(void)surface;
	*result = VK_DEVICE_GROUP_PRESENT_MODE_LOCAL_BIT_KHR;
	return VK_SUCCESS;
}

const char *const win32_names[RAVEN_VK_WIN32_COMMANDS] = {"vkCreateWin32SurfaceKHR", "vkGetPhysicalDeviceWin32PresentationSupportKHR",
	"vkGetMemoryWin32HandleKHR", "vkGetSemaphoreWin32HandleKHR", "vkImportSemaphoreWin32HandleKHR"};
void *const win32_entries[RAVEN_VK_WIN32_COMMANDS] = {(void *)create_win32_surface, (void *)win32_presentation_support,
	(void *)win32_memory_handle, (void *)win32_semaphore_handle, (void *)win32_import_semaphore};

// Their names in vulkan_core.h, whose entries the generated tables hold.
static const char *const owned[] = {
	"vkDestroySurfaceKHR", "vkGetDeviceGroupSurfacePresentModesKHR", "vkGetPhysicalDevicePresentRectanglesKHR",
	"vkGetPhysicalDeviceSurfaceCapabilities2KHR", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", "vkGetPhysicalDeviceSurfaceFormats2KHR",
	"vkGetPhysicalDeviceSurfaceFormatsKHR", "vkGetPhysicalDeviceSurfacePresentModesKHR", "vkGetPhysicalDeviceSurfaceSupportKHR",
	"vkCreateSwapchainKHR", "vkDestroySwapchainKHR", "vkGetSwapchainImagesKHR", "vkAcquireNextImageKHR", "vkAcquireNextImage2KHR",
	"vkQueuePresentKHR", "vkGetDeviceGroupPresentCapabilitiesKHR",
};

PFN_vkVoidFunction own_entry(const char *name)
{
	for (size_t index = 0; index < RAVEN_VK_WIN32_COMMANDS; ++index)
		if (!strcmp(win32_names[index], name))
			return (PFN_vkVoidFunction)win32_entries[index];
	for (size_t index = 0; index < COUNT(owned); ++index)
		if (!strcmp(owned[index], name))
			return (PFN_vkVoidFunction)entries[command_index(name)];
	return 0;
}

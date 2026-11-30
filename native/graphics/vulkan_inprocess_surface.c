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

#define COUNT(array) (sizeof (array) / sizeof *(array))

// The client area of the surface's window as width | height << 32; all ones once the window is gone.
static uint64_t extent_of(uint64_t window)
{
	return ((WINAPI uint64_t (*)(uint64_t))(uintptr_t)vulkan_doors[RAVEN_VULKAN_DOOR_EXTENT])(window);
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

const char *const win32_names[RAVEN_VK_WIN32_COMMANDS] = {"vkCreateWin32SurfaceKHR", "vkGetPhysicalDeviceWin32PresentationSupportKHR"};
void *const win32_entries[RAVEN_VK_WIN32_COMMANDS] = {(void *)create_win32_surface, (void *)win32_presentation_support};

// Their names in vulkan_core.h, whose entries the generated tables hold.
static const char *const owned[] = {
	"vkDestroySurfaceKHR", "vkGetPhysicalDeviceSurfaceCapabilities2KHR", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
	"vkGetPhysicalDeviceSurfaceSupportKHR",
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

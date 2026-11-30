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

WINAPI void hand_vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *allocator)
{
	(void)instance;
	(void)allocator;
	if (surface)
		linux_free((void *)(uintptr_t)surface);
}

const char *const win32_names[RAVEN_VK_WIN32_COMMANDS] = {"vkCreateWin32SurfaceKHR"};
void *const win32_entries[RAVEN_VK_WIN32_COMMANDS] = {(void *)create_win32_surface};

// Their names in vulkan_core.h, whose entries the generated tables hold.
static const char *const owned[] = {
	"vkDestroySurfaceKHR",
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

// The program's swap chains, which the library keeps itself. Their images are the device's own, made with memory the runtime takes into a
// device of its own on the same GPU and shows in the window (VulkanPresenter). An image the program presents goes to the runtime through
// the queue family Vulkan calls external, in the transfer source layout, and comes back in the present source layout as the program
// acquires it; until the first present, it is the program's in the present source layout.
#define _GNU_SOURCE
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "graphics/vulkan_inprocess.h"
#include "graphics/vulkan_inprocess_library.h"

#define IMAGES RAVEN_VULKAN_SWAPCHAIN_IMAGES
#define DRIVER(name) ((PFN_##name)driver_command(#name))

struct swapchain {
	VkDevice device;
	// The queue the library signals an acquired image's semaphore and fence on.
	VkQueue queue;
	uint32_t family;
	// The runtime's number for the swap chain.
	uint64_t shown;
	uint32_t count, next;
	VkImage images[IMAGES];
	VkDeviceMemory memory[IMAGES];
	// Images the program acquired and has not presented, and those the runtime has.
	uint8_t held[IMAGES], given[IMAGES];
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

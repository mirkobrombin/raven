#include "graphics/vulkan_present.h"
#include "graphics/vulkan_inprocess.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

namespace raven {

struct VulkanPresenter::Shown {
	uint64_t window = 0;
	VkFormat format = VK_FORMAT_UNDEFINED;
	VkExtent2D extent{};
	std::vector<VkImage> images;
	std::vector<VkDeviceMemory> memory;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkCommandBuffer command = VK_NULL_HANDLE;
	// What the host swap chain's image waits for, what its present waits for, the guest's work, and the end of the runtime's.
	VkSemaphore acquired = VK_NULL_HANDLE, drawn = VK_NULL_HANDLE, guest_done = VK_NULL_HANDLE;
	VkFence done = VK_NULL_HANDLE;
	// The host side, while the window has a host surface.
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	std::vector<VkImage> targets;
	VkExtent2D target_extent{};
	VkFilter filter = VK_FILTER_NEAREST;
};

std::span<const std::string_view> VulkanPresenter::doors()
{
	static constexpr std::array<std::string_view, RAVEN_VULKAN_DOORS> names = RAVEN_VULKAN_DOOR_NAMES;
	return names;
}

VulkanPresenter::VulkanPresenter(NativeProcess &process, VulkanBridge::SurfaceSource windows) : process(process), windows(std::move(windows))
{
}

VulkanPresenter::~VulkanPresenter()
{
	if (device)
		vkDeviceWaitIdle(device);
	for (auto &[number, item] : shown)
		forget(*item);
	if (device)
		vkDestroyDevice(device, nullptr);
	if (instance)
		vkDestroyInstance(instance, nullptr);
	if (guest >= 0)
		::close(guest);
}

// A descriptor the guest has open, as one of the runtime's own; -1 when it cannot be had.
int VulkanPresenter::take_descriptor(int number)
{
	return guest < 0 || number < 0 ? -1 : int(::syscall(SYS_pidfd_getfd, guest, number, 0));
}
}

// Every object of a swap chain the runtime keeps, once the device is done with them.
void VulkanPresenter::forget(Shown &item)
{
	close_target(item);
	vkDestroyCommandPool(device, item.pool, nullptr);
	vkDestroySemaphore(device, item.acquired, nullptr);
	vkDestroySemaphore(device, item.drawn, nullptr);
	vkDestroySemaphore(device, item.guest_done, nullptr);
	vkDestroyFence(device, item.done, nullptr);
	for (const auto image : item.images)
		vkDestroyImage(device, image, nullptr);
	for (const auto block : item.memory)
		vkFreeMemory(device, block, nullptr);
}

bool VulkanPresenter::dispatch(std::string_view name)
{
	const auto is = [&](int door) { return name == doors()[door]; };
	if (std::find(doors().begin(), doors().end(), name) == doors().end())
		return false;
	const auto a = process.api_arguments(3);
	// A window's client area as width | height << 32; all ones for a window that is not there.
	if (is(RAVEN_VULKAN_DOOR_EXTENT)) {
		const auto size = windows.size ? windows.size(a[0]) : std::nullopt;
		process.return_api(size ? uint64_t(size->first) | uint64_t(size->second) << 32 : ~uint64_t(0));
		return true;
	}
	if (is(RAVEN_VULKAN_DOOR_SHOWN)) {
		process.return_api(!windows.shown || windows.shown(a[0]));
		return true;
	}
	const std::lock_guard hold(lock);
	if (is(RAVEN_VULKAN_DOOR_SWAPCHAIN)) {
		raven_vulkan_swapchain record{};
		process.return_api(process.read_alone(a[0], &record, sizeof record) ? create(record) : 0);
		return true;
	}
	const auto found = shown.find(a[0]);
	if (is(RAVEN_VULKAN_DOOR_PRESENT)) {
		const int sync = int(int64_t(a[2]));
		process.return_api(uint64_t(int64_t(found == shown.end() || a[1] >= found->second->images.size() ? VK_ERROR_SURFACE_LOST_KHR :
			present(*found->second, uint32_t(a[1]), sync))));
		return true;
	}
	if (found != shown.end()) {
		vkQueueWaitIdle(queue);
		forget(*found->second);
		shown.erase(found);
	}
	process.return_api(0);
	return true;
}

}

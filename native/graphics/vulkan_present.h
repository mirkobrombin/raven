#pragma once

#include "graphics/vulkan_bridge.h"

#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <utility>

struct raven_vulkan_swapchain;
struct raven_vulkan_share;

namespace raven {

// What the runtime does for a program whose Vulkan calls run in its own process (graphics/vulkan_inprocess*.c) and that only the runtime
// can: answer for its windows, and show its swap chains' images in them. The guest's library calls the doors, private exports of
// vulkan-1.dll that stay traps, from Windows code.
//
// The images are the guest device's, whose memory the runtime takes from the guest with pidfd_getfd into a device of its own on the same
// GPU. A present has the runtime take the image from the queue family Vulkan calls external, scale it into its own swap chain over the
// window's host surface, hand it back and wait, so the image is the guest's again as the door returns. A window with no host surface yet,
// as a hidden one, shows nothing until it has one. A window another process of the prefix owns, as a browser's that Chromium's GPU
// process draws, gets the image read back into the pixels that process shows (desktop/foreign_surface.h).
//
// The library queues its presents in memory the runtime shares with the guest (struct raven_vulkan_ring), and a thread of the runtime
// shows them, so the program's thread that presents goes on without stopping, as it does on Windows.
class VulkanPresenter {
public:
	VulkanPresenter(NativeProcess &process, VulkanBridge::SurfaceSource windows);
	~VulkanPresenter();
	VulkanPresenter(const VulkanPresenter &) = delete;
	VulkanPresenter &operator=(const VulkanPresenter &) = delete;
	// The doors' names, in the order the library numbers them (graphics/vulkan_inprocess.h).
	static std::span<const std::string_view> doors();
	bool dispatch(std::string_view name);
	// Where the program's handles to shared memory are.
	void set_handle_table(NativeObjects &table) { handle_table = &table; }

private:
	struct Shown;
	uint64_t create(const raven_vulkan_swapchain &record);
	std::optional<std::pair<uint32_t, uint32_t>> client_area(uint64_t window);
	VkResult present(Shown &shown, uint32_t image, int sync);
	VkResult present_foreign(Shown &shown, uint32_t image, int sync);
	bool open_readback(Shown &shown);
	static size_t ring_size();
	uint64_t attach_ring(Shown &shown);
	void serve();
	bool open_device(const raven_vulkan_swapchain &record);
	void place_frames(Shown &shown);
	bool show_in_place(Shown &shown, uint32_t image, int descriptor);
	uint32_t let_go(Shown &shown, uint32_t next);
	bool open_target(Shown &shown);
	void close_target(Shown &shown);
	void settle(Shown &shown);
	void forget(Shown &shown);
	int take_descriptor(int guest);
	void know_guest(int process);
	bool share(raven_vulkan_share &record);
	bool open(raven_vulkan_share &record);

	NativeProcess &process;
	VulkanBridge::SurfaceSource windows;
	NativeObjects *handle_table = nullptr;
	// The resources of the program's shared memory by global number, once for each memory that has one.
	std::multimap<uint32_t, std::shared_ptr<GpuShare>> shares;
	std::mutex lock;
	int guest = -1;
	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice physical = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	uint32_t family = 0;
	uint8_t device_uuid[16]{}, driver_uuid[16]{};
	PFN_vkImportSemaphoreFdKHR import_semaphore = nullptr;
	std::map<uint64_t, std::unique_ptr<Shown>> shown;
	uint64_t next = 1;
	// The memory the swap chains' present queues share with the guest: the bell, then one queue a swap chain; the guest's address of it,
	// and the thread that shows what the queues hold.
	static constexpr size_t rings = 64, ring_offset = 64;
	uint8_t *ring_memory = nullptr;
	uint64_t ring_guest = 0;
	std::array<bool, rings> ring_used{};
	std::thread presenting;
	bool closing = false;
};

}

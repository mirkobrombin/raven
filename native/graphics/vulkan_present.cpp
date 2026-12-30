#include "graphics/vulkan_present.h"
#include "desktop/foreign_surface.h"
#include "desktop/shared_pixels.h"
#include "graphics/vulkan_inprocess.h"
#include "nt/gpu_share.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <linux/futex.h>
#include <poll.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

namespace raven {

struct VulkanPresenter::Shown {
	uint64_t window = 0;
	VkFormat format = VK_FORMAT_UNDEFINED;
	VkExtent2D extent{};
	VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
	std::vector<VkImage> images;
	std::vector<VkDeviceMemory> memory;
	VkCommandPool pool = VK_NULL_HANDLE;
	// Two presents in flight, each with its commands, what the host swap chain's image and the guest's work signal, and the end of the
	// blit: a present returns once its blit is queued and the one before it is done.
	struct Slot {
		VkCommandBuffer command = VK_NULL_HANDLE;
		VkSemaphore acquired = VK_NULL_HANDLE, guest_done = VK_NULL_HANDLE;
		VkFence done = VK_NULL_HANDLE;
		bool busy = false;
	};
	std::array<Slot, 2> slots;
	uint32_t slot = 0;
	// The host side, while the window has a host surface.
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	std::vector<VkImage> targets;
	// What the present of each host image waits for: the blit into it.
	std::vector<VkSemaphore> drawn;
	VkExtent2D target_extent{};
	VkFilter filter = VK_FILTER_NEAREST;
	// Whether the host's images are of the guest's format and size, which a copy fills: a blit draws them, dear on a software device.
	bool same = false;
	// A window another process owns: the buffer each image is read back into, and the pixels that process shows.
	bool foreign = false;
	VkBuffer readback = VK_NULL_HANDLE;
	VkDeviceMemory readback_memory = VK_NULL_HANDLE;
	void *mapped = nullptr;
	std::shared_ptr<ForeignSurface> pixels;
	// The swap chain's present queue in the memory shared with the guest, and its place there.
	raven_vulkan_ring *ring = nullptr;
	size_t ring_index = 0;
	// Images that lie in memory the window's screen can read: where, what shows them, and the images it was given that it may still
	// read, oldest first, each with the number of its present.
	std::vector<SharedFrame> frames;
	std::unique_ptr<SharedFrames> direct;
	std::deque<std::pair<uint32_t, uint32_t>> given;

	~Shown() { drop_frames(); }
	void drop_frames()
	{
		for (const auto &frame : frames)
			::close(frame.file);
		frames.clear();
	}
};

// Where in a file the memory at an address of this process lies, or nothing when it is no mapping of that file.
static std::optional<uint64_t> place_in_file(const void *memory, int file)
{
	struct stat status{};
	if (::fstat(file, &status))
		return std::nullopt;
	const uint64_t address = reinterpret_cast<uintptr_t>(memory);
	std::ifstream maps("/proc/self/maps");
	for (std::string line; std::getline(maps, line);) {
		uint64_t first = 0, last = 0, offset = 0, inode = 0;
		if (std::sscanf(line.c_str(), "%" SCNx64 "-%" SCNx64 " %*s %" SCNx64 " %*s %" SCNu64, &first, &last, &offset, &inode) == 4 &&
			first <= address && address < last)
			return inode == status.st_ino ? std::optional(address - first + offset) : std::nullopt;
	}
	return std::nullopt;
}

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
	if (presenting.joinable()) {
		{
			const std::lock_guard hold(lock);
			closing = true;
		}
		std::atomic_ref(*reinterpret_cast<uint32_t *>(ring_memory)).fetch_add(1, std::memory_order_release);
		::syscall(SYS_futex, ring_memory, FUTEX_WAKE, INT_MAX, nullptr, nullptr, 0);
		presenting.join();
	}
	if (ring_memory)
		::munmap(ring_memory, ring_size());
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
void VulkanPresenter::know_guest(int id)
{
	if (guest < 0)
		guest = int(::syscall(SYS_pidfd_open, id, 0));
}

// The memory's resource, new or already kept, as a handle of the asked type.
bool VulkanPresenter::share(raven_vulkan_share &record)
{
	if (!handle_table)
		return false;
	std::shared_ptr<GpuShare> resource;
	if (const auto found = shares.find(record.number); found != shares.end())
		resource = found->second;
	else {
		know_guest(record.process);
		const int descriptor = take_descriptor(record.fd);
		if (descriptor < 0)
			return false;
		resource = std::make_shared<GpuShare>(descriptor);
	}
	const uint32_t number = resource->global();
	record.handle = number;
	if (record.type != VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT) {
		const auto made = handle_table->add_object(resource);
		if (made.status)
			return false;
		record.handle = made.value;
	}
	if (record.number != number)
		shares.emplace(number, std::move(resource));
	record.number = number;
	return true;
}

// The resource of a handle, kept for the memory the guest opens it as, with a descriptor of it in the guest.
bool VulkanPresenter::open(raven_vulkan_share &record)
{
	const auto resource = record.type == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT ? global_gpu_share(uint32_t(record.handle)) :
		handle_table ? handle_table->object_as<GpuShare>(record.handle) : nullptr;
	const int descriptor = resource ? resource->duplicate() : -1;
	if (descriptor < 0)
		return false;
	record.fd = process.hand_descriptor(descriptor);
	::close(descriptor);
	if (record.fd < 0)
		return false;
	record.number = resource->global();
	shares.emplace(record.number, resource);
	return true;
}

int VulkanPresenter::take_descriptor(int number)
{
	return guest < 0 || number < 0 ? -1 : int(::syscall(SYS_pidfd_getfd, guest, number, 0));
}

// A window's client area, whether this process or another of the prefix owns it.
std::optional<std::pair<uint32_t, uint32_t>> VulkanPresenter::client_area(uint64_t window)
{
	if (auto size = windows.size ? windows.size(window) : std::nullopt)
		return size;
	return foreign_window_size(window);
}

// The runtime's device on the guest's GPU: the one physical device with the same device and driver, which can take its memory.
bool VulkanPresenter::open_device(const raven_vulkan_swapchain &record)
{
	const bool xcb = windows.platform == HostPlatform::xcb;
	const std::array<const char *, 2> extensions{VK_KHR_SURFACE_EXTENSION_NAME, xcb ? "VK_KHR_xcb_surface" : "VK_KHR_wayland_surface"};
	const VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "raven", 1, "raven", 1, VK_API_VERSION_1_1};
	const VkInstanceCreateInfo made{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &application, 0, nullptr, uint32_t(extensions.size()),
		extensions.data()};
	if (vkCreateInstance(&made, nullptr, &instance) != VK_SUCCESS) {
		instance = VK_NULL_HANDLE;
		return false;
	}
	uint32_t count = 0;
	vkEnumeratePhysicalDevices(instance, &count, nullptr);
	std::vector<VkPhysicalDevice> all(count);
	vkEnumeratePhysicalDevices(instance, &count, all.data());
	for (const auto candidate : all) {
		VkPhysicalDeviceIDProperties ids{};
		ids.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
		VkPhysicalDeviceProperties2 properties{};
		properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		properties.pNext = &ids;
		vkGetPhysicalDeviceProperties2(candidate, &properties);
		if (!std::memcmp(ids.deviceUUID, record.device_uuid, VK_UUID_SIZE) && !std::memcmp(ids.driverUUID, record.driver_uuid, VK_UUID_SIZE))
			physical = candidate;
	}
	if (!physical)
		return false;
	std::memcpy(device_uuid, record.device_uuid, sizeof device_uuid);
	std::memcpy(driver_uuid, record.driver_uuid, sizeof driver_uuid);
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
	std::vector<VkQueueFamilyProperties> families(count);
	vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
	for (family = 0; family < count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT); ++family) {
	}
	if (family == count)
		return false;
	vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
	std::vector<VkExtensionProperties> offered(count);
	vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, offered.data());
	std::vector<const char *> wanted{VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME};
	for (const auto &extension : offered)
		if (!std::strcmp(extension.extensionName, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME))
			wanted.push_back(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
	const float priority = 1;
	const VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &priority};
	const VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &queue_info, 0, nullptr, uint32_t(wanted.size()),
		wanted.data(), nullptr};
	if (vkCreateDevice(physical, &device_info, nullptr, &device) != VK_SUCCESS) {
		device = VK_NULL_HANDLE;
		return false;
	}
	vkGetDeviceQueue(device, family, 0, &queue);
	import_semaphore = reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(vkGetDeviceProcAddr(device, "vkImportSemaphoreFdKHR"));
	return true;
}

// The guest's images over the memory it made for them, made as it made them, and what a present needs.
uint64_t VulkanPresenter::create(const raven_vulkan_swapchain &record)
{
	// Why a program's swap chain was refused is told with RAVEN_TRACE_PRESENT.
	static const bool traced = std::getenv("RAVEN_TRACE_PRESENT");
	const auto refused = [&](const char *why) {
		if (traced)
			std::fprintf(stderr, "present: swap chain of window %llx %ux%u format %u refused: %s\n", (unsigned long long)record.window,
				record.width, record.height, record.format, why);
		return uint64_t(0);
	};
	know_guest(record.process);
	if (!device && !instance && !open_device(record))
		return refused("no runtime device on its GPU");
	if (!device || std::memcmp(device_uuid, record.device_uuid, VK_UUID_SIZE) || std::memcmp(driver_uuid, record.driver_uuid, VK_UUID_SIZE))
		return refused("another GPU than the runtime's device");
	if (!record.count || record.count > RAVEN_VULKAN_SWAPCHAIN_IMAGES)
		return refused("image count");
	auto item = std::make_unique<Shown>();
	item->window = record.window;
	item->format = VkFormat(record.format);
	item->extent = {record.width, record.height};
	item->mode = VkPresentModeKHR(record.present_mode);
	const bool ours = windows.size && windows.size(record.window);
	item->foreign = ours ? windows.lent && windows.lent(record.window) : foreign_window_size(record.window).has_value();
	bool made = true;
	for (uint32_t index = 0; index < record.count && made; ++index) {
		const VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr,
			VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		const VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external, 0, VK_IMAGE_TYPE_2D, item->format,
			{record.width, record.height, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT,
			record.linear ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL, record.usage, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, VK_IMAGE_LAYOUT_UNDEFINED};
		VkImage image = VK_NULL_HANDLE;
		const int descriptor = take_descriptor(record.fds[index]);
		if (descriptor < 0 || vkCreateImage(device, &image_info, nullptr, &image) != VK_SUCCESS) {
			if (descriptor >= 0)
				::close(descriptor);
			made = false;
			break;
		}
		item->images.push_back(image);
		VkMemoryRequirements needs;
		vkGetImageMemoryRequirements(device, image, &needs);
		const VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, image, VK_NULL_HANDLE};
		const VkImportMemoryFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, record.dedicated ? &dedicated : nullptr,
			VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, descriptor};
		const VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import, record.sizes[index], record.memory_type};
		// The import takes the descriptor over; the screen is given one of its own.
		const int kept = record.linear && windows.frames ? ::fcntl(descriptor, F_DUPFD_CLOEXEC, 0) : -1;
		if (kept >= 0)
			item->frames.push_back({kept, 0, 0});
		VkDeviceMemory memory = VK_NULL_HANDLE;
		// A successful import owns the descriptor.
		if (!(needs.memoryTypeBits & (1u << record.memory_type)) || vkAllocateMemory(device, &allocate, nullptr, &memory) != VK_SUCCESS) {
			::close(descriptor);
			made = false;
			break;
		}
		item->memory.push_back(memory);
		made = vkBindImageMemory(device, image, memory, 0) == VK_SUCCESS;
	}
	if (made)
		place_frames(*item);
	const VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		family};
	const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
	const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
	made = made && vkCreateCommandPool(device, &pool, nullptr, &item->pool) == VK_SUCCESS;
	const VkCommandBufferAllocateInfo command{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, item->pool,
		VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	for (auto &slot : item->slots)
		made = made && vkAllocateCommandBuffers(device, &command, &slot.command) == VK_SUCCESS &&
			vkCreateSemaphore(device, &semaphore, nullptr, &slot.acquired) == VK_SUCCESS &&
			vkCreateSemaphore(device, &semaphore, nullptr, &slot.guest_done) == VK_SUCCESS &&
			vkCreateFence(device, &fence, nullptr, &slot.done) == VK_SUCCESS;
	if (!made) {
		forget(*item);
		return refused("images or commands not made");
	}
	shown.emplace(next, std::move(item));
	return next++;
}

// Where the images' rows lie in the files of their memory; no frames are kept where one of them does not say.
void VulkanPresenter::place_frames(Shown &item)
{
	bool placed = item.frames.size() == item.images.size();
	for (size_t index = 0; index < item.frames.size() && placed; ++index) {
		const VkImageSubresource whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
		VkSubresourceLayout layout;
		vkGetImageSubresourceLayout(device, item.images[index], &whole, &layout);
		void *mapped = nullptr;
		if (vkMapMemory(device, item.memory[index], 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
			mapped = nullptr;
		const auto start = mapped ? place_in_file(mapped, item.frames[index].file) : std::nullopt;
		if (mapped)
			vkUnmapMemory(device, item.memory[index]);
		placed = start && layout.rowPitch <= INT32_MAX;
		if (placed)
			item.frames[index] = {item.frames[index].file, *start + layout.offset, uint32_t(layout.rowPitch)};
	}
	if (!placed)
		item.drop_frames();
}

// Shows an image from its memory once the guest's work is done; false where the window's screen does not take it so. Only for a swap
// chain with a present queue, whose library waits until the screen has let go of an image.
bool VulkanPresenter::show_in_place(Shown &item, uint32_t image, int descriptor)
{
	if (!item.direct) {
		if (item.frames.empty() || !item.ring || item.surface || (windows.shown && !windows.shown(item.window)))
			return false;
		const auto host = windows.create(item.window);
		if (!host)
			return false;
		const bool red_first = item.format == VK_FORMAT_R8G8B8A8_UNORM || item.format == VK_FORMAT_R8G8B8A8_SRGB;
		item.direct = windows.frames(*host, item.frames, item.extent.width, item.extent.height, red_first);
		if (std::getenv("RAVEN_TRACE_PRESENT"))
			std::fprintf(stderr, "present: window %llx %s\n", (unsigned long long)item.window,
				item.direct ? "shows its images from their memory" : "takes no images from their memory");
		item.drop_frames();
		if (!item.direct)
			return false;
	}
	pollfd done{descriptor, POLLIN, 0};
	while (descriptor >= 0 && ::poll(&done, 1, -1) < 0 && errno == EINTR) {
	}
	if (descriptor >= 0)
		::close(descriptor);
	item.direct->show(image);
	return true;
}

// The presents whose images the screen has let go of, the next one being `next`. The guest always finds a free image beside the one it
// draws: the screen lets go of an image as it takes in the frame after it, and one it keeps longer is taken from it.
uint32_t VulkanPresenter::let_go(Shown &item, uint32_t next)
{
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
	for (std::chrono::milliseconds longest{0};; longest = std::chrono::milliseconds(5)) {
		item.direct->listen(longest);
		while (!item.given.empty() && !item.direct->held(item.given.front().second))
			item.given.pop_front();
		if (item.given.size() + 2 <= item.images.size())
			break;
		if (std::chrono::steady_clock::now() >= deadline)
			item.given.pop_front();
	}
	return item.given.empty() ? next - 1 : item.given.front().first - 1;
}

// A swap chain over the window's host surface, once the window is on the screen and has one: the guest's format where the surface has
// it, a present that waits for the screen, and as large as the surface is or, where it lets the swap chain say, as the guest's images.
bool VulkanPresenter::open_target(Shown &item)
{
	if (item.swapchain)
		return true;
	if (!windows.create || (windows.shown && !windows.shown(item.window)))
		return false;
	const auto host = windows.create(item.window);
	if (!host)
		return false;
	VkBool32 supported = VK_FALSE;
	if (create_host_vulkan_surface(instance, *host, item.surface) != VK_SUCCESS ||
		vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, item.surface, &supported) != VK_SUCCESS || !supported) {
		close_target(item);
		return false;
	}
	VkSurfaceCapabilitiesKHR capabilities;
	uint32_t count = 0;
	vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, item.surface, &capabilities);
	vkGetPhysicalDeviceSurfaceFormatsKHR(physical, item.surface, &count, nullptr);
	std::vector<VkSurfaceFormatKHR> formats(count);
	vkGetPhysicalDeviceSurfaceFormatsKHR(physical, item.surface, &count, formats.data());
	if (formats.empty() || !(capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
		close_target(item);
		return false;
	}
	// Only the plain colour space: an uncommon one, such as pass-through, needs an extension this instance never enables.
	VkSurfaceFormatKHR format = formats.front();
	for (const auto &candidate : formats)
		if (candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
			format = candidate;
			break;
		}
	for (const auto &candidate : formats)
		if (candidate.format == item.format && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
			format = candidate;
	item.target_extent = capabilities.currentExtent.width != UINT32_MAX ? capabilities.currentExtent : item.extent;
	uint32_t images = std::max(capabilities.minImageCount + 1, 2u);
	if (capabilities.maxImageCount)
		images = std::min(images, capabilities.maxImageCount);
	// A program that does not wait for the display is not made to wait by the host's swap chain: FIFO paces each present to a refresh.
	vkGetPhysicalDeviceSurfacePresentModesKHR(physical, item.surface, &count, nullptr);
	std::vector<VkPresentModeKHR> modes(count);
	vkGetPhysicalDeviceSurfacePresentModesKHR(physical, item.surface, &count, modes.data());
	const auto offered = [&](VkPresentModeKHR mode) { return std::find(modes.begin(), modes.end(), mode) != modes.end(); };
	VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
	if (item.mode != VK_PRESENT_MODE_FIFO_KHR && offered(item.mode))
		mode = item.mode;
	else if (item.mode == VK_PRESENT_MODE_IMMEDIATE_KHR && offered(VK_PRESENT_MODE_MAILBOX_KHR))
		mode = VK_PRESENT_MODE_MAILBOX_KHR;
	VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	while (!(capabilities.supportedCompositeAlpha & alpha) && alpha < VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
		alpha = VkCompositeAlphaFlagBitsKHR(alpha << 1);
	item.same = format.format == item.format && item.target_extent.width == item.extent.width && item.target_extent.height == item.extent.height;
	const VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, nullptr, 0, item.surface, images, format.format,
		format.colorSpace, item.target_extent, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr,
		capabilities.currentTransform, alpha, mode, VK_TRUE, VK_NULL_HANDLE};
	if (vkCreateSwapchainKHR(device, &info, nullptr, &item.swapchain) != VK_SUCCESS) {
		item.swapchain = VK_NULL_HANDLE;
		close_target(item);
		return false;
	}
	vkGetSwapchainImagesKHR(device, item.swapchain, &count, nullptr);
	item.targets.resize(count);
	vkGetSwapchainImagesKHR(device, item.swapchain, &count, item.targets.data());
	const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
	item.drawn.assign(count, VK_NULL_HANDLE);
	for (auto &drawn : item.drawn)
		if (vkCreateSemaphore(device, &semaphore, nullptr, &drawn) != VK_SUCCESS) {
			close_target(item);
			return false;
		}
	VkFormatProperties source;
	vkGetPhysicalDeviceFormatProperties(physical, item.format, &source);
	item.filter = source.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
	return true;
}

void VulkanPresenter::close_target(Shown &item)
{
	if (item.swapchain || item.surface)
		vkQueueWaitIdle(queue);
	const bool hosted = item.surface || item.direct;
	item.direct.reset();
	item.given.clear();
	settle(item);
	for (const auto drawn : item.drawn)
		vkDestroySemaphore(device, drawn, nullptr);
	item.drawn.clear();
	if (item.swapchain)
		vkDestroySwapchainKHR(device, item.swapchain, nullptr);
	if (item.surface)
		vkDestroySurfaceKHR(instance, item.surface, nullptr);
	if (hosted) {
		const bool shared = std::any_of(shown.begin(), shown.end(), [&](const auto &entry) {
			return entry.second.get() != &item && entry.second->window == item.window &&
				(entry.second->surface || entry.second->direct);
		});
		if (windows.release && !shared)
			windows.release(item.window);
	}
	item.swapchain = VK_NULL_HANDLE;
	item.surface = VK_NULL_HANDLE;
	item.targets.clear();
}

// Waits for the blits still in flight, after which the guest has every image back.
void VulkanPresenter::settle(Shown &item)
{
	for (auto &slot : item.slots)
		if (slot.busy) {
			vkWaitForFences(device, 1, &slot.done, VK_TRUE, UINT64_MAX);
			vkResetFences(device, 1, &slot.done);
			slot.busy = false;
		}
}

static void barrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, uint32_t source, uint32_t target)
{
	const VkImageMemoryBarrier change{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT,
		VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, from, to, source, target, image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1,
		&change);
}

// Takes the image from the external queue family once the guest's work is done, copies or scales it into the host swap chain's image and
// hands it back. The door returns once the blit is queued and the blit of the present before the previous one is done: the guest takes the images
// of its last two presents again only after two more presents, or a settle. Out of date once the window's client area is not the images'
// extent.
VkResult VulkanPresenter::present(Shown &item, uint32_t image, int sync)
{
	if (item.foreign)
		return present_foreign(item, image, sync);
	const int descriptor = take_descriptor(sync);
	const auto size = windows.size ? windows.size(item.window) : std::nullopt;
	const VkResult answer = size && (size->first != item.extent.width || size->second != item.extent.height) ? VK_ERROR_OUT_OF_DATE_KHR
		: VK_SUCCESS;
	if (show_in_place(item, image, descriptor))
		return answer;
	auto &slot = item.slots[item.slot];
	if (slot.busy) {
		vkWaitForFences(device, 1, &slot.done, VK_TRUE, UINT64_MAX);
		vkResetFences(device, 1, &slot.done);
		slot.busy = false;
	}
	uint32_t target = 0;
	VkResult acquired = open_target(item) ? vkAcquireNextImageKHR(device, item.swapchain, UINT64_MAX, slot.acquired, VK_NULL_HANDLE, &target)
		: VK_ERROR_SURFACE_LOST_KHR;
	if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
		close_target(item);
		acquired = open_target(item) ? vkAcquireNextImageKHR(device, item.swapchain, UINT64_MAX, slot.acquired, VK_NULL_HANDLE, &target)
			: VK_ERROR_SURFACE_LOST_KHR;
	}
	// Nothing shows the frame: the guest's work it waits for is the guest's own to wait for. The blits before it are done as it returns,
	// as the guest counts this present among the two whose images the runtime may still read.
	if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
		if (descriptor >= 0)
			::close(descriptor);
		settle(item);
		return answer;
	}
	std::array<VkSemaphore, 2> waits{slot.acquired, slot.guest_done};
	uint32_t wait_count = 1;
	if (descriptor >= 0) {
		const VkImportSemaphoreFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, nullptr, slot.guest_done,
			VK_SEMAPHORE_IMPORT_TEMPORARY_BIT, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT, descriptor};
		if (import_semaphore && import_semaphore(device, &import) == VK_SUCCESS)
			wait_count = 2;
		else
			::close(descriptor);
	}
	const VkCommandBuffer command = slot.command;
	const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
	vkBeginCommandBuffer(command, &begin);
	barrier(command, item.images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_EXTERNAL,
		family);
	barrier(command, item.targets[target], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
		VK_QUEUE_FAMILY_IGNORED);
	constexpr VkImageSubresourceLayers whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	if (item.same) {
		const VkImageCopy region{whole, {0, 0, 0}, whole, {0, 0, 0}, {item.extent.width, item.extent.height, 1}};
		vkCmdCopyImage(command, item.images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, item.targets[target], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			1, &region);
	} else {
		const VkImageBlit region{whole, {{0, 0, 0}, {int32_t(item.extent.width), int32_t(item.extent.height), 1}},
			whole, {{0, 0, 0}, {int32_t(item.target_extent.width), int32_t(item.target_extent.height), 1}}};
		vkCmdBlitImage(command, item.images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, item.targets[target], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			1, &region, item.filter);
	}
	barrier(command, item.targets[target], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_QUEUE_FAMILY_IGNORED,
		VK_QUEUE_FAMILY_IGNORED);
	barrier(command, item.images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, family,
		VK_QUEUE_FAMILY_EXTERNAL);
	vkEndCommandBuffer(command);
	const std::array<VkPipelineStageFlags, 2> stages{VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT};
	const VkSubmitInfo batch{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, wait_count, waits.data(), stages.data(), 1, &command, 1,
		&item.drawn[target]};
	if (vkQueueSubmit(queue, 1, &batch, slot.done) != VK_SUCCESS)
		return VK_ERROR_DEVICE_LOST;
	slot.busy = true;
	const VkPresentInfoKHR shown_info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 1, &item.drawn[target], 1, &item.swapchain, &target,
		nullptr};
	const VkResult presented = vkQueuePresentKHR(queue, &shown_info);
	item.slot ^= 1;
	if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR)
		close_target(item);
	return answer;
}

// The buffer a foreign window's images are read back into, host cached where the device has such memory since the host reads every
// texel, and the window's shared pixels at the images' extent.
bool VulkanPresenter::open_readback(Shown &item)
{
	if (item.mapped)
		return true;
	const VkDeviceSize bytes = VkDeviceSize(item.extent.width) * item.extent.height * 4;
	const VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
	if (!bytes || vkCreateBuffer(device, &buffer, nullptr, &item.readback) != VK_SUCCESS)
		return false;
	VkMemoryRequirements needs;
	vkGetBufferMemoryRequirements(device, item.readback, &needs);
	VkPhysicalDeviceMemoryProperties types;
	vkGetPhysicalDeviceMemoryProperties(physical, &types);
	const auto type_with = [&](VkMemoryPropertyFlags flags) {
		uint32_t type = 0;
		while (type < types.memoryTypeCount && (!(needs.memoryTypeBits & (1u << type)) || (types.memoryTypes[type].propertyFlags & flags) != flags))
			++type;
		return type;
	};
	const VkMemoryPropertyFlags readable = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	uint32_t type = type_with(readable | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
	if (type == types.memoryTypeCount)
		type = type_with(readable);
	const VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, needs.size, type};
	if (type == types.memoryTypeCount || vkAllocateMemory(device, &allocate, nullptr, &item.readback_memory) != VK_SUCCESS ||
		vkBindBufferMemory(device, item.readback, item.readback_memory, 0) != VK_SUCCESS ||
		vkMapMemory(device, item.readback_memory, 0, VK_WHOLE_SIZE, 0, &item.mapped) != VK_SUCCESS) {
		item.mapped = nullptr;
		return false;
	}
	return true;
}

// Reads the image back once the guest's work is done and hands it to the window's owner as a frame, then gives the image back: the door
// returns with the frame shown, as the owner takes it. Out of date once the window's client area is not the images' extent.
VkResult VulkanPresenter::present_foreign(Shown &item, uint32_t image, int sync)
{
	const int descriptor = take_descriptor(sync);
	const auto size = client_area(item.window);
	if (!size || !open_readback(item)) {
		if (descriptor >= 0)
			::close(descriptor);
		return size ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_ERROR_SURFACE_LOST_KHR;
	}
	if (!item.pixels)
		item.pixels = ForeignSurface::open_for_drawing(item.window, item.extent.width, item.extent.height);
	auto &slot = item.slots[item.slot];
	settle(item);
	bool waits = false;
	if (descriptor >= 0) {
		const VkImportSemaphoreFdInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, nullptr, slot.guest_done,
			VK_SEMAPHORE_IMPORT_TEMPORARY_BIT, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT, descriptor};
		waits = import_semaphore && import_semaphore(device, &import) == VK_SUCCESS;
		if (!waits)
			::close(descriptor);
	}
	const VkCommandBuffer command = slot.command;
	const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
	vkBeginCommandBuffer(command, &begin);
	barrier(command, item.images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_EXTERNAL,
		family);
	const VkBufferImageCopy copy{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {item.extent.width, item.extent.height, 1}};
	vkCmdCopyImageToBuffer(command, item.images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, item.readback, 1, &copy);
	barrier(command, item.images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, family,
		VK_QUEUE_FAMILY_EXTERNAL);
	const VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
	vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
	vkEndCommandBuffer(command);
	const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	const VkSubmitInfo batch{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, waits ? 1u : 0u, &slot.guest_done, &stage, 1, &command, 0, nullptr};
	if (vkQueueSubmit(queue, 1, &batch, slot.done) != VK_SUCCESS)
		return VK_ERROR_DEVICE_LOST;
	slot.busy = true;
	settle(item);
	if (item.pixels && item.pixels->width == item.extent.width && item.pixels->height == item.extent.height) {
		std::memcpy(item.pixels->pixels->data(), item.mapped, size_t(item.extent.width) * item.extent.height * 4);
		item.pixels->publish_frame();
	}
	return size->first != item.extent.width || size->second != item.extent.height ? VK_ERROR_OUT_OF_DATE_KHR : VK_SUCCESS;
}

// The bytes of the memory the present queues share with the guest, whole pages as a mapping takes them.
size_t VulkanPresenter::ring_size()
{
	return (ring_offset + rings * sizeof(raven_vulkan_ring) + 4095) & ~size_t(4095);
}

// A present queue of its own for a swap chain, in memory the runtime maps into the guest once, with the thread that serves the queues;
// the guest's address of it, or 0 when there is none and the library presents through the door.
uint64_t VulkanPresenter::attach_ring(Shown &item)
{
	// A serial process runs the runtime only while its guest is stopped, so no thread of the runtime shows frames beside it.
	if (!process.parallel())
		return 0;
	if (!ring_memory) {
		const size_t size = ring_size();
		const int file = ::memfd_create("raven-vulkan-presents", MFD_CLOEXEC);
		void *mapped = file < 0 || ::ftruncate(file, off_t(size)) ? MAP_FAILED : ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
		uint64_t guest_address = 0;
		if (mapped != MAP_FAILED) {
			try {
				guest_address = process.map_shared(file, size);
			} catch (const std::runtime_error &) {
			}
		}
		if (file >= 0)
			::close(file);
		if (!guest_address) {
			if (mapped != MAP_FAILED)
				::munmap(mapped, size);
			return 0;
		}
		ring_memory = static_cast<uint8_t *>(mapped);
		ring_guest = guest_address;
		presenting = std::thread([this] { serve(); });
	}
	const auto unused = std::find(ring_used.begin(), ring_used.end(), false);
	if (unused == ring_used.end())
		return 0;
	*unused = true;
	item.ring_index = size_t(unused - ring_used.begin());
	item.ring = reinterpret_cast<raven_vulkan_ring *>(ring_memory + ring_offset + item.ring_index * sizeof(raven_vulkan_ring));
	*item.ring = {};
	for (auto &entry : item.ring->entries)
		entry.fd = -1;
	return ring_guest + ring_offset + item.ring_index * sizeof(raven_vulkan_ring);
}

// Raises what a present queue counts as free, waking the library where it waits for an image.
static void release_presents(raven_vulkan_ring &ring, uint32_t presents)
{
	std::atomic_ref free(ring.free);
	if (int32_t(presents - free.load(std::memory_order_relaxed)) <= 0)
		return;
	free.store(presents, std::memory_order_release);
	::syscall(SYS_futex, &ring.free, FUTEX_WAKE, INT_MAX, nullptr, nullptr, 0);
}

// The presenting thread: shows each present the queues hold, in order. A present returns once the blit of the one before the last is
// done, so all but the last two presents' images are free after it; once no queue holds more, it waits for the blits and frees them all.
void VulkanPresenter::serve()
{
	auto *const bell = reinterpret_cast<uint32_t *>(ring_memory);
	for (;;) {
		const uint32_t rung = std::atomic_ref(*bell).load(std::memory_order_acquire);
		bool worked = false;
		{
			const std::lock_guard hold(lock);
			if (closing)
				return;
			for (auto &[number, item] : shown) {
				auto *const ring = item->ring;
				if (!ring)
					continue;
				std::atomic_ref taken(ring->taken);
				for (uint32_t done = taken.load(std::memory_order_relaxed); done != std::atomic_ref(ring->queued).load(std::memory_order_acquire);
					done = taken.load(std::memory_order_relaxed)) {
					const auto &entry = ring->entries[done % RAVEN_VULKAN_RING_ENTRIES];
					const VkResult result = entry.image < item->images.size() ? present(*item, entry.image, entry.fd) : VK_ERROR_SURFACE_LOST_KHR;
					if (result != VK_SUCCESS)
						std::atomic_ref(ring->result).store(result, std::memory_order_release);
					taken.store(done + 1, std::memory_order_release);
					if (item->direct) {
						if (entry.image < item->images.size())
							item->given.emplace_back(done + 1, entry.image);
						release_presents(*ring, let_go(*item, done + 2));
					} else
						release_presents(*ring, done + 1 >= 2 ? done - 1 : 0);
					worked = true;
				}
			}
			if (!worked)
				for (auto &[number, item] : shown)
					if (item->ring && !item->direct && item->ring->free != item->ring->taken) {
						settle(*item);
						release_presents(*item->ring, item->ring->taken);
					}
		}
		if (!worked)
			::syscall(SYS_futex, bell, FUTEX_WAIT, rung, nullptr, nullptr, 0);
	}
}

// Every object of a swap chain the runtime keeps, once the device is done with them.
void VulkanPresenter::forget(Shown &item)
{
	close_target(item);
	if (item.mapped)
		vkUnmapMemory(device, item.readback_memory);
	vkDestroyBuffer(device, item.readback, nullptr);
	vkFreeMemory(device, item.readback_memory, nullptr);
	item.pixels.reset();
	vkDestroyCommandPool(device, item.pool, nullptr);
	for (const auto &slot : item.slots) {
		vkDestroySemaphore(device, slot.acquired, nullptr);
		vkDestroySemaphore(device, slot.guest_done, nullptr);
		vkDestroyFence(device, slot.done, nullptr);
	}
	if (item.ring)
		ring_used[item.ring_index] = false;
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
		const auto size = client_area(a[0]);
		process.return_api(size ? uint64_t(size->first) | uint64_t(size->second) << 32 : ~uint64_t(0));
		return true;
	}
	// Whether the window's screen takes pixels with red first as they are: Wayland compositors do, and X11 visuals and the pixels another
	// process shows have blue first.
	if (is(RAVEN_VULKAN_DOOR_RGBA)) {
		process.return_api(windows.platform == HostPlatform::wayland && windows.size && windows.size(a[0]) &&
			!(windows.lent && windows.lent(a[0])));
		return true;
	}
	if (is(RAVEN_VULKAN_DOOR_SHOWN)) {
		process.return_api(!windows.shown || windows.shown(a[0]));
		return true;
	}
	const std::lock_guard hold(lock);
	if (is(RAVEN_VULKAN_DOOR_SWAPCHAIN)) {
		raven_vulkan_swapchain record{};
		const uint64_t number = process.read_alone(a[0], &record, sizeof record) ? create(record) : 0;
		if (number) {
			const uint32_t foreign = shown.at(number)->foreign;
			const uint64_t ring = attach_ring(*shown.at(number)), places[2]{ring, ring ? ring_guest : 0};
			process.write_alone(a[0] + offsetof(raven_vulkan_swapchain, foreign), &foreign, sizeof foreign);
			process.write_alone(a[0] + offsetof(raven_vulkan_swapchain, ring), places, sizeof places);
		}
		process.return_api(number);
		return true;
	}
	if (is(RAVEN_VULKAN_DOOR_SHARE) || is(RAVEN_VULKAN_DOOR_OPEN)) {
		raven_vulkan_share record{};
		const bool done = process.read_alone(a[0], &record, sizeof record) && (is(RAVEN_VULKAN_DOOR_SHARE) ? share(record) : open(record)) &&
			process.write_alone(a[0], &record, sizeof record);
		process.return_api(uint64_t(int64_t(done ? VK_SUCCESS : VK_ERROR_INVALID_EXTERNAL_HANDLE)));
		return true;
	}
	if (is(RAVEN_VULKAN_DOOR_FORGET)) {
		if (const auto resource = shares.find(uint32_t(a[0])); resource != shares.end())
			shares.erase(resource);
		process.return_api(0);
		return true;
	}
	const auto found = shown.find(a[0]);
	if (is(RAVEN_VULKAN_DOOR_PRESENT) && uint32_t(a[1]) == RAVEN_VULKAN_SETTLE) {
		if (found != shown.end())
			settle(*found->second);
		process.return_api(uint64_t(int64_t(found == shown.end() ? VK_ERROR_SURFACE_LOST_KHR : VK_SUCCESS)));
		return true;
	}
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

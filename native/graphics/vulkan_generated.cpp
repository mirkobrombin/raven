// Commands marshaled from the Vulkan registry; see scripts/generate-vulkan-marshal.py.
#include "vulkan_marshal.h"
#include "cpu/call_cycles.h"
#include "desktop/foreign_surface.h"
#include "nt/gpu_share.h"
#include <vulkan/vulkan_wayland.h>
#ifdef RAVEN_XCB
#include <xcb/xcb.h>
#include <vulkan/vulkan_xcb.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unistd.h>
#include <stdexcept>

namespace raven {

#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include "vulkan_marshal_generated.inc"

static const GeneratedCommand *find_command(std::string_view name)
{
	const auto found = std::lower_bound(std::begin(generated_commands), std::end(generated_commands), name,
		[](const auto &command, std::string_view wanted) { return std::string_view(command.name) < wanted; });
	return found != std::end(generated_commands) && name == found->name ? found : nullptr;
}

constexpr uint32_t windows_memory_handles = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT | VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT;

uint32_t Marshal::host_memory_handle_types(uint32_t guest)
{
	return (guest & ~(windows_memory_handles | VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)) |
		(guest & windows_memory_handles ? VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT : 0);
}

uint32_t Marshal::guest_memory_handle_types(uint32_t host)
{
	return (host & ~(windows_memory_handles | VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT)) |
		(host & VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT ? windows_memory_handles : 0);
}

VkBaseOutStructure *Marshal::import_win32_memory(uint64_t guest)
{
	// VkImportMemoryWin32HandleInfoKHR: sType, pNext, handleType, then the handle and the name. A global handle is a 32-bit number;
	// memory shared by name is not supported.
	const uint32_t type = load<uint32_t>(guest + 16);
	const uint64_t handle = load<uint64_t>(guest + 24);
	if (type == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT)
		imported = global_gpu_share(static_cast<uint32_t>(handle));
	else if (type == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT && bridge.handle_table)
		imported = bridge.handle_table->object_as<GpuShare>(handle);
	auto *info = make<VkImportMemoryFdInfoKHR>(1);
	*info = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, imported ? imported->duplicate() : -1};
	import_failed = info->fd < 0;
	return reinterpret_cast<VkBaseOutStructure *>(info);
}

// A command looked up by name for a call, which RAVEN_CYCLES counts.
static const GeneratedCommand *generated_command(std::string_view name)
{
	CallCycles::instance().looked_up();
	return find_command(name);
}

uint64_t Marshal::allocate_memory(const std::vector<uint64_t> &a)
{
	context(H::VkDevice, a[0]);
	require_null(a[2]);
	auto *info = decode_array_VkMemoryAllocateInfo(*this, a[1], 1);
	if (!info->allocationSize || info->allocationSize > (256ULL << 20))
		throw std::runtime_error("unsupported Vulkan memory allocation size");
	check_writable(a[3], 8);
	VkDeviceMemory memory = VK_NULL_HANDLE;
	VulkanBridge::Memory record{VK_NULL_HANDLE, a[0], info->allocationSize};
	VkPhysicalDeviceMemoryProperties properties{};
	const auto physical = bridge.devices.at(a[0]).physical;
	vkGetPhysicalDeviceMemoryProperties(bridge.physical.at(physical).handle, &properties);
	if (info->memoryTypeIndex >= properties.memoryTypeCount)
		throw std::runtime_error("invalid Vulkan memory type index");
	record.coherent = (properties.memoryTypes[info->memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
	record.cached = (properties.memoryTypes[info->memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;
	// Treats every kind as not host-coherent, so the flushes and invalidations it needs run, and are validated, on a driver whose host-visible
	// memory is all coherent.
	if (std::getenv("RAVEN_VULKAN_NONCOHERENT"))
		record.coherent = false;
	// Shared memory holds what its other owners write.
	for (auto *next = static_cast<const VkBaseInStructure *>(info->pNext); next; next = next->pNext)
		if (next->sType == VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO || next->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR)
			record.fresh = false;
	if (import_failed)
		return static_cast<uint32_t>(VK_ERROR_INVALID_EXTERNAL_HANDLE);
	// Importing host memory would require matching external-memory flags on every bound resource. NVIDIA's driver maps host-visible
	// memory as it allocates it, so map_gpu_memory finds that mapping's descriptor only if it is kept now; vkMapMemory shares only
	// coherent memory, and none with RAVEN_VULKAN_SHADOW. Other drivers keep the descriptors of their mappings open.
	VkPhysicalDeviceProperties device_properties{};
	vkGetPhysicalDeviceProperties(bridge.physical.at(physical).handle, &device_properties);
	VkResult status;
	const auto allocate = [&] { status = vkAllocateMemory(host_device, info, nullptr, &memory); };
	if (record.coherent && device_properties.vendorID == 0x10de && !std::getenv("RAVEN_VULKAN_SHADOW"))
		record.kept = std::make_shared<const KeptDescriptors>(allocate);
	else
		allocate();
	// The driver owns an imported descriptor once the import succeeds.
	if (status != VK_SUCCESS)
		for (auto *next = static_cast<const VkBaseInStructure *>(info->pNext); next; next = next->pNext)
			if (next->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR)
				::close(reinterpret_cast<const VkImportMemoryFdInfoKHR *>(next)->fd);
	if (status == VK_SUCCESS) {
		const auto token_value = bridge.next_handle++;
		record.handle = memory;
		record.share = imported;
		bridge.memories.emplace(token_value, record);
		store<uint64_t>(a[3], token_value);
	}
	return static_cast<uint32_t>(status);
}

std::span<const std::string_view> vulkan_generated_names()
{
	static const auto names = [] {
		std::vector<std::string_view> list{"vkAllocateMemory"};
		for (const auto &command : generated_commands)
			list.emplace_back(command.name);
		std::sort(list.begin(), list.end());
		return list;
	}();
	return names;
}

void VulkanBridge::destroy_generic_objects(uint64_t device_token)
{
	const auto found = devices.find(device_token);
	if (found == devices.end())
		return;
	// Newest first: an object is destroyed before what it was built from.
	std::vector<uint64_t> owned;
	for (const auto &[token, entry] : generic)
		if (entry.device == device_token)
			owned.push_back(token);
	std::sort(owned.rbegin(), owned.rend());
	Marshal marshal(*this, process);
	marshal.context(H::VkDevice, device_token);
	for (const auto token : owned) {
		const auto entry = generic.at(token);
		try { destroy_generated_handle(marshal, static_cast<H>(entry.type), entry.host); } catch (const std::runtime_error &) {}
		generic.erase(token);
	}
}

std::span<const std::string_view> vulkan_hand_names()
{
	static constexpr std::array<std::string_view, 9> names{"vkCmdPushDescriptorSetWithTemplate", "vkCmdPushDescriptorSetWithTemplateKHR",
		"vkCreateWin32SurfaceKHR", "vkGetMemoryWin32HandleKHR", "vkGetPhysicalDeviceWin32PresentationSupportKHR", "vkGetSemaphoreWin32HandleKHR",
		"vkImportSemaphoreWin32HandleKHR",
		"vkUpdateDescriptorSetWithTemplate", "vkUpdateDescriptorSetWithTemplateKHR"};
	// The swapchain commands below wrap the generated ones; they are dispatched here first and export under their own names.
	return names;
}

// RAVEN_TRACE_FPS: once a second, how many frames the program presented, how many of them the bridge copied to a window it shows itself
// rather than the driver presenting them, and the longest gap between two frames, so a run shows its frame rate, its slowest frame and
// the path its frames take without an overlay drawn into the picture. The process id tells apart programs that share one log.
static void trace_present(bool copied)
{
	static const bool traced = std::getenv("RAVEN_TRACE_FPS");
	if (!traced)
		return;
	using clock = std::chrono::steady_clock;
	static std::mutex lock;
	static clock::time_point start, last;
	static unsigned frames = 0, copies = 0;
	static clock::duration longest{};
	const std::lock_guard hold(lock);
	const auto now = clock::now();
	if (start == clock::time_point{})
		start = last = now;
	longest = std::max(longest, now - last);
	last = now;
	++frames;
	copies += copied;
	const auto span = now - start;
	if (span < std::chrono::seconds(1))
		return;
	const auto milliseconds = [](clock::duration value) { return std::chrono::duration<double, std::milli>(value).count(); };
	std::fprintf(stderr, "raven: process %d presented %u frames in %.0f ms (%u copied), %.1f per second, the longest gap %.1f ms\n",
		int(getpid()), frames, milliseconds(span), copies, frames * 1000.0 / milliseconds(span), milliseconds(longest));
	start = now;
	frames = copies = 0;
	longest = {};
}

// A Windows surface over a guest HWND becomes a Wayland or XCB surface over the host window that shows it.
bool VulkanBridge::dispatch_hand(std::string_view name)
{
	if (name == "vkCreateWin32SurfaceKHR") {
		const auto a = process.api_arguments(4);
		Marshal marshal(*this, process);
		marshal.context(H::VkInstance, a[0]);
		marshal.require_null(a[2]);
		marshal.check_writable(a[3], 8);
		// VkWin32SurfaceCreateInfoKHR: sType, pNext, flags, hinstance, hwnd.
		if (load<uint32_t>(a[1]) != VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR)
			throw std::runtime_error("vkCreateWin32SurfaceKHR needs a Win32 surface create info");
		const auto window = load<uint64_t>(a[1] + 32);
		uint32_t status = static_cast<uint32_t>(VK_ERROR_INITIALIZATION_FAILED);
		// A window nobody sees yet has no host surface that shows frames: presenting to it would wait for frames forever.
		const bool hidden = window && surface_source.shown && !surface_source.shown(window);
		const bool elsewhere = !hidden && lent(window);
		const auto host = !hidden && !elsewhere && surface_source.create ? surface_source.create(window) : std::nullopt;
		VkSurfaceKHR surface = VK_NULL_HANDLE;
		const bool own = !host && (hidden || elsewhere || foreign_window_size(window));
		if (host) {
			const VkResult created = create_host_surface(marshal, *host, surface);
			status = static_cast<uint32_t>(created);
			const bool shared = std::any_of(surface_windows.begin(), surface_windows.end(), [window](const auto &entry) { return entry.second == window; });
			if (created != VK_SUCCESS && surface_source.release && !shared) {
				surface_source.release(window);
			}
		} else if (own) status = VK_SUCCESS;
		if (status==VK_SUCCESS) {
			const auto token=own ? next_handle++ : marshal.new_token(H::VkSurfaceKHR,reinterpret_cast<uint64_t>(surface));
			if (own) generic.emplace(token,Generic{0,static_cast<uint8_t>(H::VkSurfaceKHR),0});
			surface_windows.emplace(token,window); surface_instances.emplace(token,a[0]);
			if (own && !hidden) foreign_surfaces.insert(token);
			if (hidden) hidden_surfaces.insert(token);
			store<uint64_t>(a[3],token);
		}
		process.return_api(status);
		return true;
	}
	// vkGetMemoryWin32HandleKHR(device, VkMemoryGetWin32HandleInfoKHR {sType, pNext, memory, handleType}, handle out): the memory's
	// descriptor from the host driver becomes a shared resource, named by a new NT handle in the process or by its global number.
	if (name == "vkGetMemoryWin32HandleKHR") {
		const auto a = process.api_arguments(3);
		Marshal marshal(*this, process);
		marshal.context(H::VkDevice, a[0]);
		marshal.check_writable(a[2], 8);
		const uint64_t token = marshal.load<uint64_t>(a[1] + 16);
		const uint32_t type = marshal.load<uint32_t>(a[1] + 24);
		const auto found = memories.find(token);
		if (found == memories.end() || found->second.device != a[0])
			throw std::runtime_error("invalid Vulkan memory handle");
		auto &memory = found->second;
		if (!(type & windows_memory_handles) || !handle_table) {
			process.return_api(static_cast<uint32_t>(VK_ERROR_INVALID_EXTERNAL_HANDLE));
			return true;
		}
		if (!memory.share) {
			const VkMemoryGetFdInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, memory.handle, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
			int descriptor = -1;
			const auto status = marshal.proc<PFN_vkGetMemoryFdKHR>("vkGetMemoryFdKHR")(marshal.host_device, &info, &descriptor);
			if (status != VK_SUCCESS) {
				process.return_api(static_cast<uint32_t>(status));
				return true;
			}
			memory.share = std::make_shared<GpuShare>(descriptor);
		}
		uint64_t handle = 0;
		if (type == VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT)
			handle = memory.share->global();
		else {
			const auto made = handle_table->add_object(memory.share);
			if (made.status) {
				process.return_api(static_cast<uint32_t>(VK_ERROR_TOO_MANY_OBJECTS));
				return true;
			}
			handle = made.value;
		}
		marshal.store<uint64_t>(a[2], handle);
		process.return_api(VK_SUCCESS);
		return true;
	}
	// Semaphores are not exchanged as Windows handles yet. Translation layers ask for the handles of every shared resource whether or not
	// the extensions were enabled, so they get a clean failure.
	if (name == "vkGetSemaphoreWin32HandleKHR" || name == "vkImportSemaphoreWin32HandleKHR") {
		const bool import = name == "vkImportSemaphoreWin32HandleKHR";
		const auto a = process.api_arguments(import ? 2 : 3);
		Marshal marshal(*this, process);
		marshal.context(H::VkDevice, a[0]);
		if (!import)
			marshal.check_writable(a[2], 8);
		process.return_api(static_cast<uint32_t>(import ? VK_ERROR_INVALID_EXTERNAL_HANDLE : VK_ERROR_OUT_OF_HOST_MEMORY));
		return true;
	}
	if (name == "vkGetPhysicalDeviceWin32PresentationSupportKHR") {
		const auto a = process.api_arguments(2);
		process.return_api(queue_family_draws(a[0], static_cast<uint32_t>(a[1])) ? VK_TRUE : VK_FALSE);
		return true;
	}
	if (dispatch_own(name))
		return true;
	// An image bound over an image of a swapchain the bridge keeps takes that image's memory, as the driver never saw the swapchain.
	// VkBindImageMemoryInfo: 40 bytes, pNext at 8; VkBindImageMemorySwapchainInfoKHR: swapchain at 16 and imageIndex at 24.
	if (name == "vkBindImageMemory2" || name == "vkBindImageMemory2KHR") {
		const auto a = process.api_arguments(3);
		const uint32_t count = static_cast<uint32_t>(a[1]);
		std::vector<std::optional<VkDeviceMemory>> over;
		if (a[2] && count <= 4096) {
			over.resize(count);
			for (uint32_t index = 0; index < count; ++index) {
				uint64_t next = load<uint64_t>(a[2] + uint64_t(index) * 40 + 8);
				for (uint32_t depth = 0; next && depth < 64; ++depth, next = load<uint64_t>(next + 8))
					if (load<uint32_t>(next) == VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_SWAPCHAIN_INFO_KHR)
						over[index] = own_image_memory(load<uint64_t>(next + 16), load<uint32_t>(next + 24));
			}
		}
		if (std::any_of(over.begin(), over.end(), [](const auto &memory) { return memory.has_value(); })) {
			Marshal marshal(*this, process);
			marshal.context(H::VkDevice, a[0]);
			auto *infos = decode_array_VkBindImageMemoryInfo(marshal, a[2], count);
			for (uint32_t index = 0; index < count; ++index) {
				if (!over[index])
					continue;
				infos[index].memory = *over[index];
				infos[index].memoryOffset = 0;
				// The binding's swapchain is one the driver does not know: the chain goes on without it.
				for (auto **link = reinterpret_cast<VkBaseOutStructure **>(const_cast<void **>(&infos[index].pNext)); *link;)
					if ((*link)->sType == VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_SWAPCHAIN_INFO_KHR)
						*link = (*link)->pNext;
					else
						link = &(*link)->pNext;
			}
			const auto device = reinterpret_cast<VkDevice>(marshal.host(H::VkDevice, a[0]));
			process.return_api(static_cast<uint32_t>(marshal.proc<PFN_vkBindImageMemory2>("vkBindImageMemory2")(device, count, infos)));
			return true;
		}
	}
	// A Windows surface reports the client area of its window as its only extent and a swapchain of another size is out of date.
	// The window's size stands in for the extent of the host surface, which a Wayland surface does not have.
	if (name == "vkGetPhysicalDeviceSurfaceCapabilitiesKHR" || name == "vkCreateSwapchainKHR" || name == "vkAcquireNextImageKHR" ||
		name == "vkAcquireNextImage2KHR" || name == "vkQueuePresentKHR") {
		const auto arguments = process.api_arguments(name == "vkAcquireNextImageKHR" ? 6 : name == "vkCreateSwapchainKHR" ? 4 : 3);
		std::array<uint64_t, 4> floating{};
		try { floating = process.api_float_arguments(); } catch (const std::runtime_error &) {}
		Marshal marshal(*this, process);
		const auto window_size = [&](uint64_t surface) -> std::optional<std::pair<uint32_t, uint32_t>> {
			const auto window = surface_windows.find(surface);
			if (window == surface_windows.end())
				return std::nullopt;
			if (foreign_surfaces.contains(surface)) return foreign_size(window->second);
			return surface_source.size ? surface_source.size(window->second) : std::nullopt;
		};
		uint64_t result = 0;
		if (name == "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") {
			reveal_surface(arguments[1]);
			if (!own_surface(arguments[1]))
				result = cmd_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(*this, marshal, arguments, floating);
			else if (window_size(arguments[1]))
				marshal.store(arguments[2], own_surface_capabilities());
			else
				result = static_cast<uint32_t>(VK_ERROR_SURFACE_LOST_KHR);
			if (static_cast<int32_t>(result) == VK_SUCCESS)
				if (const auto size = window_size(arguments[1])) {
					// VkSurfaceCapabilitiesKHR: minImageCount, maxImageCount, then currentExtent, minImageExtent and maxImageExtent.
					for (const uint64_t offset : {8, 16, 24}) {
						store<uint32_t>(arguments[2] + offset, size->first);
						store<uint32_t>(arguments[2] + offset + 4, size->second);
					}
				}
		} else if (name == "vkCreateSwapchainKHR") {
			const auto surface=load<uint64_t>(arguments[1]+24);
			reveal_surface(surface);
			if (own_surface(surface)) {
				marshal.context(H::VkDevice,arguments[0]);
				marshal.require_null(arguments[2]); marshal.check_writable(arguments[3],8);
				const auto *info=decode_array_VkSwapchainCreateInfoKHR(marshal,arguments[1],1);
				uint64_t token=0;
				const auto status=create_own_swapchain(arguments[0],*info,surface_windows.at(surface),foreign_surfaces.contains(surface),token);
				if (status==VK_SUCCESS) store<uint64_t>(arguments[3],token);
				result=static_cast<uint32_t>(status);
			} else result = cmd_vkCreateSwapchainKHR(*this, marshal, arguments, floating);
			if (static_cast<int32_t>(result) == VK_SUCCESS) {
				// VkSwapchainCreateInfoKHR: surface at 24 and imageExtent at 44.
				const auto token = load<uint64_t>(arguments[3]);
				swapchains[token] = {load<uint64_t>(arguments[1] + 24), load<uint32_t>(arguments[1] + 44), load<uint32_t>(arguments[1] + 48)};
			}
		} else if (name == "vkAcquireNextImageKHR" || name == "vkAcquireNextImage2KHR") {
			// vkAcquireNextImage2KHR names the swapchain, timeout, semaphore and fence in VkAcquireNextImageInfoKHR, at 16, 24, 32 and
			// 40; the device mask names the one physical device a device of the bridge has.
			const bool second = name == "vkAcquireNextImage2KHR";
			const auto field = [&](size_t place, uint64_t offset) { return second ? load<uint64_t>(arguments[1] + offset) : arguments[place]; };
			const auto swapchain = field(1, 16);
			const auto swap=swapchains.find(swapchain);
			const bool lost=swap!=swapchains.end() && foreign_surfaces.contains(swap->second.surface) && !window_size(swap->second.surface);
			const bool shown=hidden_swapchain_shown(swapchain);
			result = lost ? static_cast<uint32_t>(VK_ERROR_SURFACE_LOST_KHR)
				: swapchain_stale(swapchain) || shown ? static_cast<uint32_t>(VK_ERROR_OUT_OF_DATE_KHR)
				: foreign_swapchains.contains(swapchain) ? static_cast<uint32_t>(acquire_own_image(marshal, arguments[0], swapchain, field(2, 24),
					field(3, 32), field(4, 40), second ? arguments[2] : arguments[5]))
				: second ? cmd_vkAcquireNextImage2KHR(*this, marshal, arguments, floating) : cmd_vkAcquireNextImageKHR(*this, marshal, arguments, floating);
			if (lost || shown)
				end_present_waits(swapchain, static_cast<VkResult>(static_cast<int32_t>(result)));
		} else if (process.serving() && !process.parallel()) {
			// A present can wait for the display; a serial process answering it while its guest spins in the stub has it run again
			// stopped at its trap.
			process.decline_served();
		} else {
			marshal.context(H::VkQueue,arguments[0]);
			if (load<uint32_t>(arguments[1]+32)>4096 || load<uint32_t>(arguments[1]+16)>4096)
				throw std::runtime_error("Vulkan present array count exceeds limit");
			auto *info=decode_array_VkPresentInfoKHR(marshal,arguments[1],1);
			const auto results=load<uint64_t>(arguments[1]+56);
			if (results) marshal.check_writable(results,size_t(info->swapchainCount)*4);
			if (info->swapchainCount && !info->pImageIndices)
				throw std::runtime_error("Vulkan present has no image indices");
			// VkPresentInfoKHR: pSwapchains at 40.
			const auto list = load<uint64_t>(arguments[1] + 40);
			std::vector<uint64_t> tokens(info->swapchainCount);
			for (uint32_t index = 0; index < info->swapchainCount; ++index)
				tokens[index] = load<uint64_t>(list + uint64_t(index) * 8);
			const auto foreign=present_foreign(arguments[0],*info,tokens);
			const auto host_queue=queues.at(arguments[0]).handle;
			result=static_cast<uint32_t>(foreign ? *foreign : detached_present(host_queue,[=] {
				return vkQueuePresentKHR(host_queue,info);
			}));
			if (static_cast<int32_t>(result) >= VK_SUCCESS)
				trace_present(foreign.has_value());
			if (static_cast<int32_t>(result) == VK_SUCCESS) {
				for (uint32_t index = 0; index < info->swapchainCount; ++index) {
					const auto token=tokens[index];
					const auto swap=swapchains.find(token);
					const bool lost=swap!=swapchains.end() && foreign_surfaces.contains(swap->second.surface) && !window_size(swap->second.surface);
					// A swap chain made while its window was hidden took its frame for nobody; the next is for the host window.
					const bool shown=hidden_swapchain_shown(token);
					if (lost || shown || swapchain_stale(token)) {
						const auto status=lost ? VK_ERROR_SURFACE_LOST_KHR : shown ? VK_ERROR_OUT_OF_DATE_KHR : VK_SUBOPTIMAL_KHR;
						result=static_cast<uint32_t>(status);
						if (info->pResults) info->pResults[index]=status;
						if (lost || shown) end_present_waits(token,status);
					}
				}
			}
			if (results) marshal.write(results,info->pResults,size_t(info->swapchainCount)*4);
		}
		process.return_api(result);
		return true;
	}
	const bool push_template = name == "vkCmdPushDescriptorSetWithTemplate" || name == "vkCmdPushDescriptorSetWithTemplateKHR";
	if (push_template || name == "vkUpdateDescriptorSetWithTemplate" || name == "vkUpdateDescriptorSetWithTemplateKHR") {
		const auto a = process.api_arguments(push_template ? 5 : 4);
		Marshal marshal(*this, process);
		marshal.context(push_template ? H::VkCommandBuffer : H::VkDevice, a[0]);
		const auto template_token = a[push_template ? 1 : 2];
		const auto host_template = marshal.host(H::VkDescriptorUpdateTemplate, template_token);
		const auto entries = templates.find(template_token);
		if (entries == templates.end())
			throw std::runtime_error("descriptor update template was not created through the bridge");
		// The guest data holds guest handle tokens where the entries say descriptors live; the driver gets the same layout with host handles.
		size_t extent = 0;
		const auto element_size = [](VkDescriptorType type) -> size_t {
			switch (type) {
			case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: return 8;
			case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
			case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: return sizeof(VkDescriptorBufferInfo);
			case VK_DESCRIPTOR_TYPE_SAMPLER: case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
			case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: return sizeof(VkDescriptorImageInfo);
			default: throw std::runtime_error("unsupported descriptor type in a template update");
			}
		};
		for (const auto &entry : entries->second)
			if (entry.descriptorCount)
				extent = std::max(extent, entry.offset + (entry.descriptorCount - 1) * entry.stride + element_size(entry.descriptorType));
		std::vector<uint8_t> data(extent, 0);
		for (const auto &entry : entries->second)
			for (uint32_t index = 0; index < entry.descriptorCount; ++index) {
				const auto at = entry.offset + size_t(index) * entry.stride;
				const auto guest = a[push_template ? 4 : 3] + at;
				if (entry.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || entry.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER) {
					const uint64_t view = marshal.host(H::VkBufferView, marshal.load<uint64_t>(guest));
					std::memcpy(data.data() + at, &view, 8);
				} else if (entry.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || entry.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
					entry.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || entry.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) {
					auto info = marshal.load<VkDescriptorBufferInfo>(guest);
					info.buffer = reinterpret_cast<VkBuffer>(marshal.host(H::VkBuffer, reinterpret_cast<uint64_t>(info.buffer)));
					std::memcpy(data.data() + at, &info, sizeof info);
				} else {
					auto info = marshal.load<VkDescriptorImageInfo>(guest);
					// Only the members the descriptor type reads are handles; the others are not initialised by programs and stay null.
					const bool uses_sampler = entry.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER || entry.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
					const bool uses_view = entry.descriptorType != VK_DESCRIPTOR_TYPE_SAMPLER;
					info.sampler = uses_sampler ? reinterpret_cast<VkSampler>(marshal.host(H::VkSampler, reinterpret_cast<uint64_t>(info.sampler))) : VK_NULL_HANDLE;
					info.imageView = uses_view ? reinterpret_cast<VkImageView>(marshal.host(H::VkImageView, reinterpret_cast<uint64_t>(info.imageView))) : VK_NULL_HANDLE;
					std::memcpy(data.data() + at, &info, sizeof info);
				}
			}
		if (push_template)
			marshal.proc<PFN_vkCmdPushDescriptorSetWithTemplateKHR>("vkCmdPushDescriptorSetWithTemplate")(
				reinterpret_cast<VkCommandBuffer>(marshal.host(H::VkCommandBuffer, a[0])),
				reinterpret_cast<VkDescriptorUpdateTemplate>(host_template),
				reinterpret_cast<VkPipelineLayout>(marshal.host(H::VkPipelineLayout, a[2])), uint32_t(a[3]), data.data());
		else
			marshal.proc<PFN_vkUpdateDescriptorSetWithTemplate>("vkUpdateDescriptorSetWithTemplate")(marshal.host_device,
				reinterpret_cast<VkDescriptorSet>(marshal.host(H::VkDescriptorSet, a[1])),
				reinterpret_cast<VkDescriptorUpdateTemplate>(host_template), data.data());
		process.return_api(0);
		return true;
	}
	return false;
}

VkResult VulkanBridge::create_host_surface(Marshal &marshal, const HostSurface &host, VkSurfaceKHR &surface)
{
	return create_host_vulkan_surface(marshal.host_instance, host, surface);
}

// A surface made over a hidden window takes the host surface of its window once the window shows: the token the program holds stays,
// as a Windows surface outlives the window being hidden or shown. Until the host has a surface for the window, it stays the bridge's.
void VulkanBridge::reveal_surface(uint64_t surface)
{
	const auto window = surface_windows.find(surface);
	const auto instance = surface_instances.find(surface);
	const auto token = generic.find(surface);
	if (!hidden_surfaces.contains(surface) || window == surface_windows.end() || instance == surface_instances.end() || token == generic.end() ||
		!surface_source.shown || !surface_source.shown(window->second) || !surface_source.create)
		return;
	if (lent(window->second)) {
		hidden_surfaces.erase(surface);
		foreign_surfaces.insert(surface);
		return;
	}
	const auto host = surface_source.create(window->second);
	if (!host)
		return;
	Marshal marshal(*this, process);
	marshal.context(H::VkInstance, instance->second);
	VkSurfaceKHR made = VK_NULL_HANDLE;
	if (create_host_surface(marshal, *host, made) != VK_SUCCESS) {
		const bool shared = std::any_of(surface_windows.begin(), surface_windows.end(), [&](const auto &entry) {
			return entry.first != surface && entry.second == window->second && !hidden_surfaces.contains(entry.first);
		});
		if (surface_source.release && !shared)
			surface_source.release(window->second);
		return;
	}
	token->second.host = reinterpret_cast<uint64_t>(made);
	hidden_surfaces.erase(surface);
}

std::optional<std::pair<uint32_t, uint32_t>> VulkanBridge::foreign_size(uint64_t window) const
{
	return lent(window) && surface_source.size ? surface_source.size(window) : foreign_window_size(window);
}

// A swap chain the bridge keeps over a surface that was hidden when it was made: out of date once the window shows.
bool VulkanBridge::hidden_swapchain_shown(uint64_t swapchain) const
{
	const auto found = swapchains.find(swapchain);
	if (found == swapchains.end() || !foreign_swapchains.contains(swapchain))
		return false;
	// One made while hidden has no pixels to show, wherever the window is shown now.
	if (foreign_surfaces.contains(found->second.surface))
		return !foreign_swapchains.at(swapchain)->surface;
	if (!hidden_surfaces.contains(found->second.surface))
		return true;
	const auto window = surface_windows.find(found->second.surface);
	return window != surface_windows.end() && surface_source.shown && surface_source.shown(window->second);
}

bool VulkanBridge::swapchain_stale(uint64_t swapchain) const
{
	const auto found = swapchains.find(swapchain);
	if (found == swapchains.end())
		return false;
	const auto window = surface_windows.find(found->second.surface);
	if (window == surface_windows.end())
		return false;
	const auto size = foreign_surfaces.contains(found->second.surface) ? foreign_size(window->second) :
		surface_source.size ? surface_source.size(window->second) : std::nullopt;
	return size && (size->first != found->second.width || size->second != found->second.height);
}

void VulkanBridge::remember_template(uint64_t token, const VkDescriptorUpdateTemplateCreateInfo *info)
{
	templates[token].assign(info->pDescriptorUpdateEntries, info->pDescriptorUpdateEntries + info->descriptorUpdateEntryCount);
}

bool vulkan_generated_is_device(std::string_view name)
{
	if (name == "vkAllocateMemory" || name == "vkUpdateDescriptorSetWithTemplate" || name == "vkUpdateDescriptorSetWithTemplateKHR" ||
		name == "vkCmdPushDescriptorSetWithTemplate" || name == "vkCmdPushDescriptorSetWithTemplateKHR")
		return true;
	const auto *command = generated_command(name);
	return command && command->device;
}

bool VulkanBridge::dispatch_generated(std::string_view name)
{
	if (name == "vkAllocateMemory") {
		const auto arguments = process.api_arguments(4);
		Marshal marshal(*this, process);
		process.return_api(marshal.allocate_memory(arguments));
		return true;
	}
	const auto *command = generated_command(name);
	return command && run_generated(*command);
}

bool VulkanBridge::run_generated(const GeneratedCommand &command)
{
	const auto arguments = process.api_arguments(command.arguments);
	std::array<uint64_t, 4> floating{};
	try { floating = process.api_float_arguments(); } catch (const std::runtime_error &) {}
	Marshal marshal(*this, process);
	process.return_api(command.function(*this, marshal, arguments, floating));
	return true;
}

const GeneratedCommand *VulkanBridge::beside_route(std::string_view name)
{
	// The other dispatchers take their calls by name before the generated commands do (see dispatch_tables). dispatch_hand also wraps some
	// swapchain and memory calls the lists leave out: the presents and acquires answered beside the turn go by their names. A call that
	// dispatch_hand or dispatch_own wraps and that joins vulkan_beside_api must join `wrapped` too.
	for (const auto names : {vulkan_resource_names(), vulkan_enumerate_names(), vulkan_query_names(), vulkan_hand_names()})
		if (std::find(names.begin(), names.end(), name) != names.end())
			return nullptr;
	static constexpr std::array<std::string_view, 4> wrapped{"vkAllocateMemory", "vkAcquireNextImageKHR", "vkAcquireNextImage2KHR", "vkQueuePresentKHR"};
	return std::find(wrapped.begin(), wrapped.end(), name) != wrapped.end() ? nullptr : find_command(name);
}

}

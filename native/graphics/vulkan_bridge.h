#pragma once

#include "cpu/native_cpu.h"
#include "desktop/presentation.h"
#include "pe/module_set.h"
#include "shared_gpu_memory.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vulkan/vulkan.h>

namespace raven {

// Names of the memory, buffer, command and synchronisation entry points, in byte order.
std::span<const std::string_view> vulkan_resource_names();
std::span<const std::string_view> vulkan_enumerate_names();
std::span<const std::string_view> vulkan_query_names();
// Entry points written by hand on top of the generated ones: Windows surfaces over host windows and updates through descriptor templates.
std::span<const std::string_view> vulkan_hand_names();
// Commands marshaled from the Vulkan registry; empty when the registry was not available at build time.
std::span<const std::string_view> vulkan_generated_names();
bool vulkan_generated_is_device(std::string_view name);

// A host instance's surface over a host window, on the window system the window is on.
VkResult create_host_vulkan_surface(VkInstance instance, const HostSurface &host, VkSurfaceKHR &surface);

class Marshal;
class NativeObjects;
class GpuShare;
// A generated command (vulkan_marshal_generated.inc).
struct GeneratedCommand;

class VulkanBridge {
public:
	VulkanBridge(NativeProcess &process, const ModuleSet &modules) : process(process), modules(modules) {}
	// The table the NT handles of shared memory go into: the process's own.
	void set_handle_table(NativeObjects &table) { handle_table = &table; }
	~VulkanBridge();
	VulkanBridge(const VulkanBridge &) = delete;
	VulkanBridge &operator=(const VulkanBridge &) = delete;
	static std::span<const std::string_view> exports();
	// A call in the runtime's turn: it holds the bridge's tables alone.
	bool dispatch(std::string_view name);
	// A call a guest thread makes beside the turn: recording (vkCmd*, and beginning, ending and resetting a command buffer or its pool),
	// submitting, presenting, acquiring an image, the waits on fences and semaphores, and writing descriptors into sets or reading them out.
	// It only reads the tables, which it shares with the other threads that call at once; the program keeps each command buffer, pool,
	// queue and descriptor set to one thread at a time, as Vulkan asks of it, and the guest's view of
	// mapped memory has a lock of its own (see coherence). A wait blocks the calling thread alone, and gives up when `called_away` says the
	// thread is wanted elsewhere: it throws, and the call goes the usual way.
	bool dispatch_beside(std::string_view name, const GeneratedCommand *route);
	// The generated command that answers a call served beside the turn, found once by name; none for a call the hand-written commands
	// take, which goes by its name.
	static const GeneratedCommand *beside_route(std::string_view name);
	void set_called_away(std::function<bool()> check) { called_away = std::move(check); }
	// The host display and surface over a local window. Foreign windows present through shared pixels instead.
	struct SurfaceSource {
		std::function<std::optional<HostSurface>(uint64_t window)> create;
		std::function<void(uint64_t window)> release;
		// The client area of the window: what a Windows surface reports as its extent.
		std::function<std::optional<std::pair<uint32_t, uint32_t>>(uint64_t window)> size;
		// Whether the window's top-level window is on the screen.
		std::function<bool(uint64_t window)> shown;
		// The window system whose surface extension serves the Windows one.
		HostPlatform platform = HostPlatform::wayland;
		// Images to show in the window's surface as they lie in memory (DesktopPresentation::shared_frames).
		std::function<std::unique_ptr<SharedFrames>(const HostSurface &surface, std::span<const SharedFrame> images, uint32_t width,
			uint32_t height, bool red_first)> frames = {};
		// Whether the window lies inside one of another process, which shows it: its frames go to pixels, as those for a window another
		// process owns do.
		std::function<bool(uint64_t window)> lent = {};
	};
	void set_surface_source(SurfaceSource value) { surface_source = std::move(value); }

	friend class Marshal;
	// Brings the guest's view of mapped memory and the driver's in line before and after work the driver does.
	void synchronize_to_device(uint64_t device)
	{
		const std::lock_guard hold(coherence);
		shadow_to_device(device);
		// Work the device runs can write any of its memory.
		for (auto &[token, memory] : memories)
			if (memory.device == device)
				memory.fresh = false;
	}
	void synchronize_from_device(uint64_t device)
	{
		const std::lock_guard hold(coherence);
		shadow_from_device(device, cached_memory);
	}
	// Reading a timeline semaphore makes the work behind a new value visible; the same value again brings nothing the last read did not.
	void synchronize_after_counter(uint64_t device, uint64_t semaphore, uint64_t value)
	{
		const std::lock_guard hold(coherence);
		const auto [seen, fresh] = counters.try_emplace(semaphore, value);
		if (!fresh && seen->second == value)
			return;
		seen->second = value;
		shadow_from_device(device, cached_memory);
	}
	// How a guest thread waits while the others run: `park` returns true once the condition holds, or false once the wake time, when
	// there is one, has passed; `wake` may be called from any host thread, even one that outlives the scheduler, to have the scheduler look
	// at the conditions again.
	using Park = std::function<bool(std::function<bool()>, std::optional<std::chrono::steady_clock::time_point>)>;
	void set_blocking(Park park_thread, std::function<void()> wake_scheduler)
	{
		park = std::move(park_thread);
		wake = std::move(wake_scheduler);
	}
	// Runs a driver call that can take long, such as a present, on a host thread of its own; the guest thread that made it waits for it
	// while the process's other threads go on, as they do on Windows. When the guest thread is made to leave meanwhile, `cancel` is set
	// and the call is waited for, since it reads what the thread's frame decoded.
	VkResult detached(std::function<VkResult()> work, std::atomic<bool> *cancel = nullptr, uint64_t device = 0);
	// A wait the driver does with `timeout` in nanoseconds, detached the same way unless it only polls.
	VkResult detached_wait(std::function<VkResult(uint64_t slice)> wait, uint64_t timeout, uint64_t device = 0);

private:
	NativeProcess &process;
	const ModuleSet &modules;
	// The tables of handles below. A thread that parks for the driver gives its hold up meanwhile, as the turn's other calls run then
	// (see TablesRelease); the entry points a device has looked up are kept under a lock of their own, as recording calls look them up
	// while they share the tables.
	std::shared_mutex tables;
	static inline thread_local unsigned tables_held = 0;
	// Whether the calling thread shares the tables, as a call beside the turn does.
	static inline thread_local bool tables_shared = false;
	// Gives up the calling thread's hold of the tables, sole or shared, over a scope, however deep, and takes it back after.
	struct TablesRelease {
		VulkanBridge &bridge;
		const unsigned held;
		const bool shared;
		explicit TablesRelease(VulkanBridge &owner) : bridge(owner), held(std::exchange(tables_held, 0u)), shared(std::exchange(tables_shared, false))
		{
			if (held)
				bridge.tables.unlock();
			if (shared)
				bridge.tables.unlock_shared();
		}
		~TablesRelease()
		{
			if (held)
				bridge.tables.lock();
			if (shared)
				bridge.tables.lock_shared();
			tables_held = held;
			tables_shared = shared;
		}
		TablesRelease(const TablesRelease &) = delete;
		TablesRelease &operator=(const TablesRelease &) = delete;
	};
	std::mutex procedures_lock;
	// One bridge for the life of the process, where its address can be a later bridge's.
	const uint64_t identity = [] { static std::atomic<uint64_t> next{1}; return next++; }();
	// The shadows of mapped memory and the counters last read, which threads that submit or wait beside the turn bring in line at once.
	std::mutex coherence;
	// Set on a host thread while it answers a call beside the turn: its driver calls run there, without the scheduler.
	static inline thread_local bool beside_call = false;
	std::function<bool()> called_away;
	bool dispatch_tables(std::string_view name);
	Park park;
	std::function<void()> wake;
	struct Workers;
	std::shared_ptr<Workers> workers;
	void wait_device_workers(uint64_t device);
	// Set when the bridge goes: a detached wait whose thread ended without unwinding (serial host) stops at its next slice.
	std::atomic<bool> ending{false};
	std::map<uint64_t, VkInstance> instances;
	struct Physical { VkPhysicalDevice handle; uint64_t instance; };
	std::map<uint64_t, Physical> physical;
	struct Device {
		VkDevice handle; uint64_t physical;
		std::map<std::string, PFN_vkVoidFunction, std::less<>> procedures;
		// The family of the first queue the device was made with, for work the bridge does on the device before the program has
		// asked for a queue.
		uint32_t family = 0;
	};
	std::map<uint64_t, Device> devices;
	// The maps a handle is translated through are hashed: every recorded command looks its handles up.
	struct Queue { VkQueue handle; uint64_t device; uint32_t family, index; };
	std::unordered_map<uint64_t, Queue> queues;
	// Device memory with the guest-visible shadow that stands in for a host mapping, and the other resources a guest device owns.
	struct Memory {
		VkDeviceMemory handle; uint64_t device; VkDeviceSize size;
		void *host = nullptr; uint64_t shadow = 0; VkDeviceSize offset = 0, mapped = 0;
		// The range the driver maps: the guest's own for host-coherent memory, and for the other kinds the guest's widened to whole
		// non-coherent atoms within the allocation, so the range flushed and invalidated is one the driver accepts.
		VkDeviceSize host_offset = 0, host_size = 0;
		uint64_t mapping_base = 0;
		bool coherent = false;
		// Host-cached memory reads back cheaply; the other host-visible kinds are write-combined, where every byte read is slow.
		bool cached = false;
		// No submit of its device and no mapping has written it since it was allocated, so its contents are undefined.
		bool fresh = true;
		// The descriptor the driver mapped it through as it allocated it, open while it lives.
		// shortcut: one open descriptor for each host-coherent allocation counts against RLIMIT_NOFILE; close it after the first mapping
		// if a program runs out.
		std::shared_ptr<const KeptDescriptors> kept;
		std::vector<uint8_t> snapshot;
		// The guest's shadow is a memfd the host maps as well, so comparing it with the driver's mapping never goes through the debugger
		// interface: `view` is the host's window on the same bytes as the guest address `shadow`.
		int shadow_file = -1;
		uint8_t *view = nullptr;
		size_t view_size = 0;
		// The memory as Windows handles name it, from the first time one is asked for or from the handle it was imported from.
		std::shared_ptr<GpuShare> share;
	};
	std::unordered_map<uint64_t, Memory> memories;
	// The process's handle table, where the NT handles of shared memory live.
	NativeObjects *handle_table = nullptr;
	// The last value read from each timeline semaphore.
	std::unordered_map<uint64_t, uint64_t> counters;
	struct Buffer { VkBuffer handle; uint64_t device; };
	std::unordered_map<uint64_t, Buffer> buffers;
	struct Pool { VkCommandPool handle; uint64_t device; };
	std::unordered_map<uint64_t, Pool> pools;
	struct CommandBuffer { VkCommandBuffer handle; uint64_t device, pool; };
	std::unordered_map<uint64_t, CommandBuffer> command_buffers;
	struct Fence { VkFence handle; uint64_t device; };
	std::unordered_map<uint64_t, Fence> fences;
	// Shader modules, descriptor and pipeline objects: one host handle each, owned by a device token.
	enum class Kind { shader, set_layout, pipeline_layout, pipeline, pool, image, image_view, semaphore, render_pass, framebuffer, sampler };
	struct Object { uint64_t handle; uint64_t device; Kind kind; uint64_t parent = 0; bool borrowed = false; };
	std::unordered_map<uint64_t, Object> objects;
	// Descriptor sets, which a renderer allocates by the thousand a frame beside the turn: under a lock of their own, as the recording
	// calls that read them share the tables; a set's token goes into next_handle under it, while every other one holds the tables alone.
	// A set's record goes when the set is freed or its pool is reset or destroyed.
	struct Set { VkDescriptorSet handle; uint64_t device; };
	std::shared_mutex sets_lock;
	std::unordered_map<uint64_t, Set> sets;
	// The tokens of each pool's sets, by the device's token and the pool's host handle; the most sets the table held at once.
	std::map<std::pair<uint64_t, uint64_t>, std::unordered_set<uint64_t>> pool_sets;
	size_t pending_sets = 0, most_sets = 0;
	bool dispatch_enumerate(std::string_view name);
	bool dispatch_hand(std::string_view name);
	SurfaceSource surface_source;
	// Surface tokens and the guest windows behind them.
	std::map<uint64_t, uint64_t> surface_windows;
	// The instance token each of those surfaces was created from.
	std::map<uint64_t, uint64_t> surface_instances;
	// Surfaces over windows another process owns or shows. These and the hidden ones below have no host surface: the bridge answers their
	// surface and swapchain commands.
	std::set<uint64_t> foreign_surfaces;
	// Surfaces over windows whose top-level window was hidden when they were made: they present nowhere, as on Windows. Once the window
	// is shown the same surface gets the host surface that shows it (reveal_surface), and a swap chain made while it was hidden is out
	// of date, so the program makes another over what the host shows.
	std::set<uint64_t> hidden_surfaces;
	// The client area of a window a foreign surface is over.
	std::optional<std::pair<uint32_t, uint32_t>> foreign_size(uint64_t window) const;
	bool lent(uint64_t window) const { return window && surface_source.lent && surface_source.lent(window); }
	bool own_surface(uint64_t surface) const { return foreign_surfaces.contains(surface) || hidden_surfaces.contains(surface); }
	void reveal_surface(uint64_t surface);
	bool hidden_swapchain_shown(uint64_t swapchain) const;
	// The host surface over the host window that shows a guest window, made from the instance the marshal has in context.
	VkResult create_host_surface(Marshal &marshal, const HostSurface &host, VkSurfaceKHR &surface);
	struct ForeignSwapchain;
	std::map<uint64_t, std::shared_ptr<ForeignSwapchain>> foreign_swapchains;
	bool dispatch_own(std::string_view name);
	static VkSurfaceCapabilitiesKHR own_surface_capabilities();
	// Presentation is the bridge's own work or goes through a host window, so a family can present when it can draw.
	bool queue_family_draws(uint64_t physical,uint32_t family) const;
	VkResult create_own_swapchain(uint64_t device,const VkSwapchainCreateInfoKHR &info,uint64_t window,bool foreign,uint64_t &token);
	// vkAcquireNextImageKHR and vkAcquireNextImage2KHR on such a swapchain: the program's tokens, and where the index goes.
	VkResult acquire_own_image(Marshal &marshal,uint64_t device,uint64_t swapchain,uint64_t timeout,uint64_t semaphore,uint64_t fence,
		uint64_t index);
	// The memory of an image of such a swapchain, which an image the program binds over it takes; nothing for another swapchain.
	std::optional<VkDeviceMemory> own_image_memory(uint64_t swapchain,uint32_t index) const;
	// `tokens` are the program's handles of the swapchains in `info`.
	std::optional<VkResult> present_foreign(uint64_t queue,const VkPresentInfoKHR &info,const std::vector<uint64_t> &tokens);
	// What threads that call at once share of a host queue. The bridge signals an image it hands out through a queue, which a program
	// keeps apart neither from its presents on that queue nor from its submits there from other threads: the acquire waits until no
	// present is in flight, and its submission, the program's and the presents hold `submission`. Entries are made under
	// queue_uses_lock and never removed, so a thread that counts a present down keeps its own.
	struct QueueUse {
		std::atomic<uint32_t> presents{0};
		std::mutex submission;
	};
	std::unordered_map<VkQueue, std::unique_ptr<QueueUse>> queue_uses;
	std::mutex queue_uses_lock;
public:
	QueueUse &queue_use(VkQueue queue);
private:
	// The images the program holds in the bridge's own swapchains and the presents in flight change under `images_lock`; an acquire
	// that waits for them beside the turn waits on `images_changed`, one in the turn through the scheduler.
	std::mutex images_lock;
	std::condition_variable images_changed;
	void images_moved();
	VkResult detached_present(VkQueue queue,std::function<VkResult()> work,uint64_t device=0);
	void release_foreign_swapchains(uint64_t device);
	// Ends the waits for the frames not shown yet of a swapchain the bridge keeps, with the status that ends its presents.
	void end_present_waits(uint64_t swapchain,VkResult status);
	void forget_foreign_swapchain(uint64_t token);
	// The fences of presents to destroyed swapchains that the GPU may not have finished: each goes once signalled, or with its device,
	// as a destroy in the turn must not wait for the GPU (under images_lock).
	struct PendingFence { uint64_t device_token; VkDevice device; std::shared_ptr<VkFence_T> fence; };
	std::vector<PendingFence> pending_fences;
	// A swapchain's surface token and the extent it was created with; a surface whose window changed size makes it out of date.
	struct Swapchain { uint64_t surface; uint32_t width, height; };
	std::map<uint64_t, Swapchain> swapchains;
	bool swapchain_stale(uint64_t swapchain) const;
	// What each descriptor update template writes, for updates that pass handles in raw data.
	std::map<uint64_t, std::vector<VkDescriptorUpdateTemplateEntry>> templates;
public:
	void remember_template(uint64_t token, const VkDescriptorUpdateTemplateCreateInfo *info);
private:
	bool dispatch_queries(std::string_view name);
	// A pNext chain of plain structures mirrored into host memory: the guest address of each element and a host copy of it.
	struct ChainEntry { uint64_t guest; std::vector<uint8_t> host; };
	std::vector<ChainEntry> mirror_chain(uint64_t first, bool strict) const;
	// Links the host copies and returns the first one, or null for an empty chain.
	static void *link_chain(std::vector<ChainEntry> &chain);
	// Writes what the host filled in back to the guest structures, leaving their sType and pNext alone.
	void copy_back_chain(const std::vector<ChainEntry> &chain) const;
	// Host names for the extension names a guest enables; false when one is not offered to guests.
	bool host_extension_names(const std::vector<std::string> &guest, bool device, std::vector<std::string> &host) const;
	void destroy_object(const VkDevice &device, const Object &object);
	// Objects created by generated commands that no hand-written map owns.
	struct Generic { uint64_t host; uint8_t type; uint64_t device; };
	std::unordered_map<uint64_t, Generic> generic;
	bool dispatch_generated(std::string_view name);
	bool run_generated(const GeneratedCommand &command);
	void destroy_generic_objects(uint64_t device_token);
	uint64_t next_handle = 0x5600000000000001ULL;
	void destroy_device(uint64_t token);
	// Copies between a guest shadow and the host mapping behind it, moving only the bytes that changed on one side.
	void shadow_to_device(uint64_t device);
	// Flushes or invalidates the driver's whole mapping of memory that is not host-coherent.
	void mapped_range(const Memory &memory, bool invalidate);
	// Maps a shadow the guest and the host share, or releases one.
	uint64_t make_shadow(Memory &memory, size_t size);
	void drop_shadow(Memory &memory);
	// Which mapped memory a read back covers. Waiting on the device reads back host-cached memory only: write-combined memory is where a
	// program writes for the device, and reading all of it at every wait costs uncached reads of each mapping. A program that reads such
	// memory invalidates the ranges it reads, which reads back the memory they name whatever its kind.
	enum ReadBack { cached_memory, named_memory };
	void shadow_from_device(uint64_t device, ReadBack scope, const std::vector<uint64_t> &named = {});
	bool dispatch_resource(std::string_view name);
	template<typename T> T load(uint64_t address) const;
	template<typename T> void store(uint64_t address, const T &value) const;
	void check_writable(uint64_t address, size_t size) const;
	std::string string(uint64_t address);
};

template<typename T> T VulkanBridge::load(uint64_t address) const
{
	T result{};
	const auto bytes = process.read_memory(address, sizeof(T));
	std::memcpy(&result, bytes.data(), sizeof(T));
	return result;
}

template<typename T> void VulkanBridge::store(uint64_t address, const T &value) const
{
	process.write_memory(address, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&value), sizeof(T)));
}

}

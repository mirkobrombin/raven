#pragma once

#include <stdint.h>

// The record the runtime hands raven_vulkan_inprocess in the guest's Vulkan library (vulkan_inprocess.c) through unix_call: the
// guest's Linux side and the runtime's doors, and back the commands' names and Windows entries, both arrays of `count` addresses in the
// guest.
#define RAVEN_VULKAN_INPROCESS_VERSION 7
#define RAVEN_VULKAN_INPROCESS_LIBRARY "raven-vulkan-linux.so"

// The doors: private exports of the runtime's vulkan-1.dll the library calls from Windows code for what only the runtime knows, as a
// window's client area (see VulkanPresenter). By number, and their names in the same order.
#define RAVEN_VULKAN_DOOR_EXTENT 0
#define RAVEN_VULKAN_DOOR_SWAPCHAIN 1
#define RAVEN_VULKAN_DOOR_PRESENT 2
#define RAVEN_VULKAN_DOOR_RETIRE 3
#define RAVEN_VULKAN_DOOR_SHOWN 4
#define RAVEN_VULKAN_DOOR_SHARE 5
#define RAVEN_VULKAN_DOOR_OPEN 6
#define RAVEN_VULKAN_DOOR_FORGET 7
#define RAVEN_VULKAN_DOOR_RGBA 8
#define RAVEN_VULKAN_DOORS 9
#define RAVEN_VULKAN_DOOR_NAMES \
	{"raven_vulkan_extent", "raven_vulkan_swapchain", "raven_vulkan_present", "raven_vulkan_retire", "raven_vulkan_shown", \
		"raven_vulkan_share", "raven_vulkan_open", "raven_vulkan_forget", "raven_vulkan_rgba"}

// A swap chain the program made, as raven_vulkan_swapchain(&record) hands it to the runtime, which answers a number for it or 0. The
// images are 2D, one level and one layer, optimally tiled unless `linear` and exclusive to a queue family; each has memory of its own, whose opaque file
// descriptor in the guest the runtime takes as the door is called.
// raven_vulkan_present(number, image, sync_fd) shows an image the program presented, after the work a sync file the guest has open
// stands for, or at once for -1; it answers a VkResult. It returns before the runtime is done with that image, which the guest takes
// back after the next present returns, or after raven_vulkan_present(number, RAVEN_VULKAN_SETTLE, -1). raven_vulkan_retire(number) forgets the swap chain. raven_vulkan_shown(window)
// answers whether the window is on the screen.
#define RAVEN_VULKAN_SWAPCHAIN_IMAGES 8
#define RAVEN_VULKAN_SETTLE 0xffffffffu

struct raven_vulkan_swapchain {
	uint64_t window;
	// The guest's process, whose descriptors the runtime takes.
	int32_t process;
	uint8_t device_uuid[16], driver_uuid[16];
	uint32_t format, width, height, usage, count, memory_type;
	// Whether the driver asks each image's memory to be a dedicated allocation; otherwise none is, so the program can bind other images
	// to it as a swap chain's.
	uint32_t dedicated;
	// The VkPresentModeKHR the program asked for, which the runtime's own swap chain follows where the host offers it.
	uint32_t present_mode;
	// Written by the runtime as it takes the swap chain: whether another process of the prefix owns the window, whose client area
	// the library then asks for on each acquire, since no present of its own tells it of a resize or the window's end.
	uint32_t foreign;
	// Whether the images are linear and enough of them that the window's screen can read them from their memory while the program draws the
	// next ones: those of a device that is the processor, for a program that does not wait for the display.
	uint32_t linear;
	// Written by the runtime as it takes the swap chain: the guest's addresses of the swap chain's present queue and of the bell that
	// wakes the runtime's presenting thread, both in memory the runtime shares with the guest; 0 for none, when the library presents
	// through the door.
	uint64_t ring, bell;
	uint64_t sizes[RAVEN_VULKAN_SWAPCHAIN_IMAGES];
	int32_t fds[RAVEN_VULKAN_SWAPCHAIN_IMAGES];
};

// A swap chain's presents, queued by the library without a door each, as a driver's queue takes a present without waiting for the screen:
// the library writes the entry of its `queued`th present, counts it, adds one to the bell and wakes the runtime on it; the runtime counts
// in `taken` the presents it has taken, with their sync files, and in `free` those whose images it no longer reads, waking the library on
// `free`. A present that is not shown sets `result` to its VkResult, which the library reads and clears.
#define RAVEN_VULKAN_RING_ENTRIES RAVEN_VULKAN_SWAPCHAIN_IMAGES
struct raven_vulkan_ring {
	uint32_t queued, taken, free;
	int32_t result;
	struct {
		uint32_t image;
		int32_t fd;
	} entries[RAVEN_VULKAN_RING_ENTRIES];
};

// Memory the program shares by Windows handles. raven_vulkan_share(&record) has the runtime keep a resource for the memory a descriptor of
// the guest is for, or takes the one `number` names, and writes its number and a handle of the asked type for it; raven_vulkan_open(&record)
// finds the resource of a handle and gives the guest a new descriptor of its memory. Both answer a VkResult, and each number they first
// give is kept until raven_vulkan_forget(number).
struct raven_vulkan_share {
	int32_t process, fd;
	uint32_t type, number;
	uint64_t handle;
};

struct raven_vulkan_inprocess {
	uint64_t version;
	uint64_t side;
	uint64_t count, names, entries;
	uint64_t doors[RAVEN_VULKAN_DOORS];
};

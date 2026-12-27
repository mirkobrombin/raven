#pragma once

// What the files of the guest's Vulkan library (vulkan_inprocess*.c) share: the commands' tables (vulkan_inprocess.inc) and the way a
// Windows entry runs Linux code.
#define VK_NO_PROTOTYPES
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan_core.h>

#define WINAPI __attribute__((ms_abi))

extern const char *const command_names[];
// The extensions of the header the tables come from: a newer one can have commands the library has no entry for.
extern const char *const known_extensions[];
extern const size_t known_extension_count;
extern void *driver[];
extern unsigned char exported[];
extern void *const entries[];

// The runtime's doors (vulkan_inprocess.h), called from Windows code.
extern uint64_t vulkan_doors[];

// Runs function(record) as Linux code, on the thread's Linux stack (see cpu/linux_side.h).
void linux_call(uint64_t (*function)(void *), void *record);
// The C library's malloc and free, for Windows code.
void *linux_allocate(size_t size);
void linux_free(void *memory);
// The driver's command for a name the library has an entry for; null for any other name.
void *driver_command(const char *name);
int command_index(const char *name);

// The lock of a queue the program got (vulkan_inprocess_queue.c), for Linux code; nothing for any other queue.
void queue_lock(VkQueue queue);
void queue_unlock(VkQueue queue);
// A queue the program got from a device, and its family; null for none.
VkQueue device_queue(VkDevice device, uint32_t *family);
// The family of such a queue; UINT32_MAX for any other queue.
uint32_t queue_family(VkQueue queue);
// Gives a queue of a device its lock.
void remember_queue(VkDevice device, uint32_t family, VkQueue queue);

// The window a surface shows (vulkan_inprocess_surface.c).
uint64_t surface_window(VkSurfaceKHR surface);
// Keeps the physical device a device was made on, for its swap chains (vulkan_inprocess_swapchain.c).
void remember_device(VkDevice device, VkPhysicalDevice physical, uint32_t family, int presents);
// Whether a device answers a command of the library's swap chains: only one the program made with VK_KHR_swapchain does.
int device_answers(VkDevice device, const char *name);

// The commands the library answers whatever the driver has, its surfaces' and swap chains', and those of vulkan_win32.h, which the
// generated tables do not hold (vulkan_inprocess_surface.c): the entry for a name, null for any other name.
PFN_vkVoidFunction own_entry(const char *name);
extern const char *const win32_names[];
extern void *const win32_entries[];
#define RAVEN_VK_WIN32_COMMANDS 5

// The commands on the handles Windows shares memory and semaphores by (vulkan_inprocess_sharing.c).
WINAPI VkResult win32_memory_handle(VkDevice device, const void *info, uint64_t *handle);
WINAPI VkResult win32_semaphore_handle(VkDevice device, const void *info, uint64_t *handle);
WINAPI VkResult win32_import_semaphore(VkDevice device, const void *info);
// Changes the Windows handle types a structure chain names to the driver's for a call, and back after it: `changed` has room for
// RAVEN_HANDLE_CHANGES and keeps what goes back.
struct handle_change {
	uint32_t *types, asked;
};
#define RAVEN_HANDLE_CHANGES 4
size_t host_handle_types(const void *chain, struct handle_change *changed);
void windows_handle_types(const struct handle_change *changed, size_t count);

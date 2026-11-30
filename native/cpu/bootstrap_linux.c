// The guest with the host's C library: the dynamic loader has set it up before main reaches the runtime's gate, so Linux libraries
// such as the Vulkan loader can live in the process beside the Windows code. Windows code on x86-64 never touches FS, which keeps the
// C library's thread pointer.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>

#include "cpu/linux_side.h"

// The selector of Syscall User Dispatch of the thread (see agent.S): while it says block, a system call outside the agent's page
// stops the thread for the runtime.
static __thread volatile uint8_t *selector;

__attribute__((ms_abi)) static void bind_thread(volatile uint8_t *thread_selector)
{
	selector = thread_selector;
}

// Calls a Linux function from Windows code: the kernel lets the thread's system calls through until the function returns.
__attribute__((ms_abi)) static uint64_t unix_call(uint64_t (*function)(void *), void *arguments)
{
	volatile uint8_t *const kept = selector;
	const uint8_t previous = kept ? *kept : 0;
	if (kept)
		*kept = 0;
	const uint64_t result = function(arguments);
	if (kept)
		*kept = previous;
	return result;
}

static uint64_t open_library(void *arguments)
{
	struct raven_linux_open *const open = arguments;
	return (uint64_t)(uintptr_t)dlopen(open->name, RTLD_NOW | RTLD_LOCAL);
}

static uint64_t find_symbol(void *arguments)
{
	struct raven_linux_symbol *const symbol = arguments;
	return (uint64_t)(uintptr_t)dlsym(symbol->library, symbol->name);
}

static const struct raven_linux_side side = {
	.version = RAVEN_LINUX_SIDE_VERSION,
	.bind_thread = (uint64_t)(uintptr_t)bind_thread,
	.unix_call = (uint64_t)(uintptr_t)unix_call,
	.open_library = (uint64_t)(uintptr_t)open_library,
	.find_symbol = (uint64_t)(uintptr_t)find_symbol,
};

int main(void)
{
	// The runtime reads the table from RDI where the guest first stops.
	__asm__ volatile("mov %0, %%rdi\n\tjmp raven_gate" : : "r"(&side) : "rdi", "memory");
	__builtin_unreachable();
}

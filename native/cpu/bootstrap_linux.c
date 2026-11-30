// The guest with the host's C library: the dynamic loader has set it up before main reaches the runtime's gate, so Linux libraries
// such as the Vulkan loader can live in the process beside the Windows code.
//
// A thread that calls Linux code borrows a thread block of the C library: unix_call loads it into FS for the call, which Windows code
// on x86-64 never uses, and lets the thread's system calls through until the Linux function returns.
// Built without stack protection: until a thread block is loaded, FS holds nothing the code may read.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <sys/auxv.h>
#include <sys/syscall.h>

#include "cpu/linux_side.h"

#ifndef HWCAP2_FSGSBASE
#define HWCAP2_FSGSBASE 2
#endif
#define ARCH_SET_FS 0x1002

static int fsgsbase;

static uint64_t teb_word(uint64_t offset)
{
	uint64_t value;
	__asm__ volatile("mov %%gs:(%1), %0" : "=r"(value) : "r"(offset));
	return value;
}

static void set_teb_word(uint64_t offset, uint64_t value)
{
	__asm__ volatile("mov %0, %%gs:(%1)" : : "r"(value), "r"(offset) : "memory");
}

static long raw_syscall(long number, long a1, long a2, long a3)
{
	long result;
	__asm__ volatile("syscall" : "=a"(result) : "a"(number), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
	return result;
}

static uint64_t thread_pointer(void)
{
	uint64_t value = 0;
	if (fsgsbase)
		__asm__ volatile("rdfsbase %0" : "=r"(value));
	else
		raw_syscall(SYS_arch_prctl, 0x1003, (long)&value, 0);
	return value;
}

// Only with system calls let through: without FSGSBASE the kernel sets FS.
static void set_thread_pointer(uint64_t value)
{
	if (fsgsbase)
		__asm__ volatile("wrfsbase %0" : : "r"(value) : "memory");
	else
		raw_syscall(SYS_arch_prctl, ARCH_SET_FS, (long)value, 0);
}

// Gives the calling thread its selector and a thread block of its own, which the TEB keeps (see linux_side.h). The first thread
// already has the block the C library gave it. Returns the thread block, 0 when the thread has none.
__attribute__((ms_abi)) static uint64_t bind_thread(volatile uint8_t *selector)
{
	set_teb_word(RAVEN_TEB_LINUX_SELECTOR, (uint64_t)(uintptr_t)selector);
	if (teb_word(RAVEN_TEB_LINUX_THREAD))
		return teb_word(RAVEN_TEB_LINUX_THREAD);
	const uint8_t previous = *selector;
	*selector = 0;
	uint64_t block = thread_pointer();
	*selector = previous;
	set_teb_word(RAVEN_TEB_LINUX_THREAD, block);
	return block;
}

// Calls a Linux function from Windows code, with the thread's block in FS and its system calls let through until it returns.
__attribute__((ms_abi)) static uint64_t unix_call(uint64_t (*function)(void *), void *arguments)
{
	volatile uint8_t *const selector = (volatile uint8_t *)(uintptr_t)teb_word(RAVEN_TEB_LINUX_SELECTOR);
	const uint64_t block = teb_word(RAVEN_TEB_LINUX_THREAD);
	if (!selector || !block)
		return 0;
	const uint8_t previous = *selector;
	*selector = 0;
	const uint64_t kept = thread_pointer();
	set_thread_pointer(block);
	const uint64_t result = function(arguments);
	set_thread_pointer(kept);
	*selector = previous;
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
	fsgsbase = (getauxval(AT_HWCAP2) & HWCAP2_FSGSBASE) != 0;
	// The runtime reads the table from RDI where the guest first stops.
	__asm__ volatile("mov %0, %%rdi\n\tjmp raven_gate" : : "r"(&side) : "rdi", "memory");
	__builtin_unreachable();
}

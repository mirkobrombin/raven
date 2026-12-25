// The guest with the host's C library: the dynamic loader has set it up before main reaches the runtime's gate, so Linux libraries
// such as the Vulkan loader can live in the process beside the Windows code.
//
// Each thread of the guest is a task of its own, which the runtime starts and ends, not a thread of the C library. A thread that calls
// Linux code borrows the thread block of a C library thread made for it, which stays parked meanwhile: unix_call loads it into FS for
// the call, which Windows code on x86-64 never uses, and lets the thread's system calls through until the Linux function returns.
// Built without stack protection: until a thread block is loaded, FS holds nothing the code may read.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/auxv.h>
#include <sys/mman.h>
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

static long raw_syscall6(long number, long a1, long a2, long a3, long a4, long a5, long a6)
{
	register long r10 __asm__("r10") = a4, r8 __asm__("r8") = a5, r9 __asm__("r9") = a6;
	long result;
	__asm__ volatile("syscall" : "=a"(result) : "a"(number), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
	return result;
}

// A wait names its timeout, none: the kernel reads it from R10, which raw_syscall leaves as it was, and whatever was there made each
// wait end at once, so a parked thread spun in the kernel.
static long futex(uint32_t *word, int operation, uint32_t value)
{
	return raw_syscall6(SYS_futex, (long)word, operation, value, 0, 0, 0);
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

// A request for a thread block: the factory thread takes it from the list, and the parked thread made for it answers.
struct block_request {
	struct block_request *next;
	uint32_t answered;
	uint64_t thread_pointer;
};

static struct block_request *requests;
static uint32_t factory_bell;

static void *parked(void *argument)
{
	struct block_request *const request = argument;
	static __thread uint32_t released;
	__atomic_store_n(&request->thread_pointer, thread_pointer(), __ATOMIC_RELAXED);
	__atomic_store_n(&request->answered, 1, __ATOMIC_RELEASE);
	futex(&request->answered, FUTEX_WAKE_PRIVATE, 1);
	while (!__atomic_load_n(&released, __ATOMIC_ACQUIRE))
		futex(&released, FUTEX_WAIT_PRIVATE, 0);
	return 0;
}

static void *factory(void *unused)
{
	(void)unused;
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&attributes, 65536);
	for (;;) {
		const uint32_t bell = __atomic_load_n(&factory_bell, __ATOMIC_ACQUIRE);
		struct block_request *taken = __atomic_exchange_n(&requests, 0, __ATOMIC_ACQUIRE);
		if (!taken) {
			futex(&factory_bell, FUTEX_WAIT_PRIVATE, bell);
			continue;
		}
		while (taken) {
			struct block_request *const next = taken->next;
			pthread_t thread;
			if (pthread_create(&thread, &attributes, parked, taken) != 0) {
				__atomic_store_n(&taken->answered, 1, __ATOMIC_RELEASE);
				futex(&taken->answered, FUTEX_WAKE_PRIVATE, 1);
			}
			taken = next;
		}
	}
	return 0;
}

// The block the C library gave the first thread, which the first thread to bind takes: Windows code runs with FS at 0, which is how the
// runtime tells it from Linux code.
static uint64_t first_block;

// Where a thread block holds the number of its task, 0 when it was not found. The C library writes it into the locks that the kernel
// hands over (priority inheritance, as in NVIDIA's driver), and the kernel lets only the task of that number release them. So a block
// holds the number of the thread that borrows it, not the parked thread's.
static uint64_t task_number_offset;

static void find_task_number(uint64_t block)
{
	const uint32_t number = (uint32_t)raw_syscall(SYS_gettid, 0, 0, 0);
	for (uint64_t offset = 0; offset < 1024 && !task_number_offset; offset += sizeof number)
		if (*(const uint32_t *)(uintptr_t)(block + offset) == number)
			task_number_offset = offset;
}

// Gives the calling thread its selector and a thread block of its own, which the TEB keeps (see linux_side.h). Returns the thread
// block, 0 when none could be made.
__attribute__((ms_abi)) static uint64_t bind_thread(volatile uint8_t *selector)
{
	set_teb_word(RAVEN_TEB_LINUX_SELECTOR, (uint64_t)(uintptr_t)selector);
	if (teb_word(RAVEN_TEB_LINUX_THREAD))
		return teb_word(RAVEN_TEB_LINUX_THREAD);
	const uint8_t previous = *selector;
	*selector = 0;
	uint64_t block = __atomic_exchange_n(&first_block, 0, __ATOMIC_ACQ_REL);
	if (!block) {
		struct block_request request = {0};
		request.next = __atomic_load_n(&requests, __ATOMIC_RELAXED);
		while (!__atomic_compare_exchange_n(&requests, &request.next, &request, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
		}
		__atomic_add_fetch(&factory_bell, 1, __ATOMIC_RELEASE);
		futex(&factory_bell, FUTEX_WAKE_PRIVATE, 1);
		while (!__atomic_load_n(&request.answered, __ATOMIC_ACQUIRE))
			futex(&request.answered, FUTEX_WAIT_PRIVATE, 0);
		block = __atomic_load_n(&request.thread_pointer, __ATOMIC_RELAXED);
	}
	if (block && task_number_offset)
		*(uint32_t *)(uintptr_t)(block + task_number_offset) = (uint32_t)raw_syscall(SYS_gettid, 0, 0, 0);
	// The stack's lowest page stays a guard. Straight system calls: with FS at 0 the C library's functions, and resolving them, may not
	// run.
	const long mapped = block ? raw_syscall6(SYS_mmap, 0, RAVEN_LINUX_STACK_SIZE, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0) : -1;
	uint8_t *const stack = mapped < 0 && mapped > -4096 ? MAP_FAILED : (uint8_t *)mapped;
	if (stack != MAP_FAILED)
		raw_syscall(SYS_mprotect, (long)(uintptr_t)stack, 4096, PROT_NONE);
	*selector = previous;
	if (stack == MAP_FAILED)
		return 0;
	set_teb_word(RAVEN_TEB_LINUX_STACK, (uint64_t)(uintptr_t)(stack + RAVEN_LINUX_STACK_SIZE));
	set_teb_word(RAVEN_TEB_LINUX_THREAD, block);
	return block;
}

// Runs function(arguments) with RSP at the top of the given stack, back on the caller's stack when it returns.
uint64_t raven_run_on_stack(uint64_t (*function)(void *), void *arguments, uint64_t top);
__asm__(".text\n"
	"raven_run_on_stack:\n"
	"\tpush %rbp\n"
	"\tmov %rsp, %rbp\n"
	"\tmov %rdx, %rsp\n"
	"\tand $-16, %rsp\n"
	"\tmov %rdi, %rax\n"
	"\tmov %rsi, %rdi\n"
	"\tcall *%rax\n"
	"\tmov %rbp, %rsp\n"
	"\tpop %rbp\n"
	"\tret\n");

// Calls a Linux function from Windows code, with the thread's block in FS, on the thread's Linux stack, and its system calls let through
// until it returns. A thread the runtime gave a selector binds on its first call.
__attribute__((ms_abi)) static uint64_t unix_call(uint64_t (*function)(void *), void *arguments)
{
	volatile uint8_t *const selector = (volatile uint8_t *)(uintptr_t)teb_word(RAVEN_TEB_LINUX_SELECTOR);
	if (!selector || (!teb_word(RAVEN_TEB_LINUX_THREAD) && !bind_thread(selector)))
		return 0;
	const uint64_t block = teb_word(RAVEN_TEB_LINUX_THREAD), top = teb_word(RAVEN_TEB_LINUX_STACK);
	const uint8_t previous = *selector;
	*selector = 0;
	const uint64_t kept = thread_pointer();
	set_thread_pointer(block);
	// A call made while Linux code already runs on the stack, through Windows code it called back, stays where it is.
	const uint64_t here = (uint64_t)(uintptr_t)__builtin_frame_address(0);
	const uint64_t result = here < top && here >= top - RAVEN_LINUX_STACK_SIZE ? function(arguments)
		: raven_run_on_stack(function, arguments, top);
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
	pthread_t thread;
	if (pthread_create(&thread, 0, factory, 0) != 0)
		return 1;
	first_block = thread_pointer();
	find_task_number(first_block);
	// The runtime reads the table from RDI where the guest first stops.
	__asm__ volatile("mov %0, %%rdi\n\tjmp raven_gate" : : "r"(&side) : "rdi", "memory");
	__builtin_unreachable();
}

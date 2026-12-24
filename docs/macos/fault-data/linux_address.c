// Which address a signal handler gets on Linux on ARM64 for a load at an address that is not canonical for x64, and where mmap puts memory
// (docs/macos/translation.md, "Addresses that are not canonical").
//   gcc -O1 -o linux_address linux_address.c && ./linux_address
#define _GNU_SOURCE
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/utsname.h>

static sigjmp_buf back;
static volatile uint64_t seen;

static void handler(int signal, siginfo_t *info, void *context)
{
	(void)signal, (void)context;
	seen = (uint64_t)info->si_addr;
	siglongjmp(back, 1);
}

int main(void)
{
	static const uint64_t addresses[] = {0x0000800000000040, 0xffff7ffffffffe00, 0x0100000000000040,
		0xff00000000000040, 0xdeadbeefdeadbeef};
	struct utsname system;
	uname(&system);
	printf("%s %s\n", system.release, system.machine);
	// 0x800 is SA_EXPOSE_TAGBITS, which glibc's headers do not have.
	for (int flags = 0; flags <= 0x800; flags += 0x800) {
		struct sigaction action = {.sa_sigaction = handler, .sa_flags = SA_SIGINFO | flags};
		sigaction(SIGSEGV, &action, NULL);
		sigaction(SIGBUS, &action, NULL);
		for (unsigned i = 0; i < sizeof addresses / sizeof *addresses; ++i) {
			if (!sigsetjmp(back, 1))
				*(volatile uint8_t *)addresses[i];
			printf("flags %#5x, load at %016lx: si_addr %016lx\n", flags, addresses[i], seen);
		}
	}
	printf("mmap: %p\n", mmap(NULL, 1 << 26, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
	return 0;
}

// Ubuntu 24.04 in a container on an Apple M5:
//   6.8.0-117-generic aarch64
//   flags     0, load at 0000800000000040: si_addr 0000800000000040
//   flags     0, load at ffff7ffffffffe00: si_addr ffff7ffffffffe00
//   flags     0, load at 0100000000000040: si_addr 0000000000000040
//   flags     0, load at ff00000000000040: si_addr 0000000000000040
//   flags     0, load at deadbeefdeadbeef: si_addr deadbeefdeadbeef
//   flags 0x800, load at 0000800000000040: si_addr 0000800000000040
//   flags 0x800, load at ffff7ffffffffe00: si_addr ffff7ffffffffe00
//   flags 0x800, load at 0100000000000040: si_addr 0100000000000040
//   flags 0x800, load at ff00000000000040: si_addr ff00000000000040
//   flags 0x800, load at deadbeefdeadbeef: si_addr deadbeefdeadbeef
//   mmap: 0xf86745000000

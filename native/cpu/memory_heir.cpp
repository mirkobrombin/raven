#include "memory_heir.h"

#include <atomic>
#include <cerrno>
#include <climits>
#include <csignal>
#include <cstdint>
#include <ctime>
#include <linux/futex.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace raven {

namespace {

std::atomic<uint32_t> settled;

// Runs on the memory of the process, its C library's state included, so it only makes system calls.
int heir(void *)
{
	::syscall(SYS_prctl, PR_SET_PDEATHSIG, SIGKILL, 0, 0, 0);
	const bool closed = ::syscall(SYS_close_range, 0U, ~0U, 0U) == 0;
	const auto process = ::syscall(SYS_getppid);
	settled.store(1, std::memory_order_release);
	::syscall(SYS_futex, &settled, FUTEX_WAKE, INT_MAX, nullptr, nullptr, 0);
	// The signal ends it with the process; it looks as well, should the signal not come.
	while (closed && ::syscall(SYS_getppid) == process) {
		const timespec second{1, 0};
		::syscall(SYS_nanosleep, &second, nullptr);
	}
	::syscall(SYS_exit_group, 0);
	return 0;
}

}

void leave_memory_to_heir()
{
	alignas(16) static char stack[16384];
	// The heir takes none of the process's signals.
	sigset_t all;
	::sigfillset(&all);
	::sigprocmask(SIG_SETMASK, &all, nullptr);
	if (::clone(heir, stack + sizeof stack, CLONE_VM, nullptr) < 0)
		return;
	// The process ends only once the heir let go of its descriptors, whose other ends learn of the end by them.
	const timespec most{0, 50'000'000};
	while (!settled.load(std::memory_order_acquire))
		if (::syscall(SYS_futex, &settled, FUTEX_WAIT, 0, &most, nullptr, 0) < 0 && errno == ETIMEDOUT)
			break;
}

}

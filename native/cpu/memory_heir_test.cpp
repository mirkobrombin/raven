#include "memory_heir.h"

#include <chrono>
#include <csignal>
#include <iostream>
#include <poll.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

// A process with memory to give back, ended with a code; the time between the end of its pipe and the kernel saying it is over.
static double ended_after(bool heir)
{
	int ends[2];
	check(::pipe(ends) == 0, "no pipe");
	const pid_t child = ::fork();
	if (child == 0) {
		constexpr size_t size = 256 << 20;
		auto *const memory = static_cast<char *>(::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
		::madvise(memory, size, MADV_NOHUGEPAGE);
		for (size_t at = 0; at < size; at += 4096)
			memory[at] = 1;
		::close(ends[0]);
		if (heir)
			raven::leave_memory_to_heir();
		const char byte = 1;
		if (::write(ends[1], &byte, 1) != 1)
			::_exit(1);
		::_exit(7);
	}
	::close(ends[1]);
	char byte = 0;
	check(::read(ends[0], &byte, 1) == 1, "the process did not get to its end");
	const auto start = std::chrono::steady_clock::now();
	int status = 0;
	check(::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 7, "the process lost its exit code");
	const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
	check(::read(ends[0], &byte, 1) == 0, "the heir kept a descriptor of the process");
	::close(ends[0]);
	return took.count();
}

int main()
{
	// The heir comes to this process once its own is gone, so that its end can be waited for here.
	check(::prctl(PR_SET_CHILD_SUBREAPER, 1) == 0, "cannot take over orphans");
	const double alone = ended_after(false), left = ended_after(true);
	const auto start = std::chrono::steady_clock::now();
	int status = 0;
	check(::waitpid(-1, &status, __WALL) > 0 && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "the heir did not end with its process");
	const std::chrono::duration<double> lived = std::chrono::steady_clock::now() - start;
	check(lived.count() < 5, "the heir outlived its process");
	check(::waitpid(-1, &status, __WALL) == -1, "more than one heir");
	std::cout << "PASS: a process ends in " << left << " ms with an heir, in " << alone << " ms without\n";
}

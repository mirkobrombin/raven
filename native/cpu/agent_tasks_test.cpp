#include "agent.h"
#include "agent_tasks.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <csignal>
#include <iostream>
#include <cstring>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

// The table of tasks in the agent's hands, as threads of the runtime share it: one host thread waits for its task while another forgets
// the task's whole group, as the end of a guest does. The wait goes on with the task it found, whatever the table holds by then. Built
// with the address sanitizer too, where a wait that kept a task the table had freed stops the program.
// The bell of a host thread asleep for its task: the agent's ring routine, run as a served stub runs it, wakes the wait at once, and a
// bell that rang before the wait sends the wait back without sleeping.
// The signal frame of a processor without XSAVE, whose context lies closer to the top of the stack than the C library's ucontext_t is long.

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

static void forgotten_while_waiting()
{
	const pid_t child = fork();
	check(child >= 0, "cannot start a task to wait for");
	if (child == 0) {
		pause();
		_exit(0);
	}
	std::vector<uint64_t> words(512);
	raven::agent::Task task;
	task.task = child;
	task.group = child;
	task.process = child;
	task.block = words.data();
	raven::agent::hold(task);
	std::atomic<bool> waiting = false;
	pid_t result = 0;
	int error = 0;
	std::thread waiter([&] {
		int status = 0;
		waiting = true;
		result = raven::agent::wait(child, &status, 0);
		error = errno;
	});
	while (!waiting)
		std::this_thread::yield();
	// The wait sleeps in slices of 10 ms: the group goes while it sleeps, and it wakes into a table without its task.
	std::this_thread::sleep_for(std::chrono::milliseconds(2));
	raven::agent::release_group(child);
	// Killed before the join, so a wait that came too late to find the task in the table, and went to waitpid, ends as well.
	kill(child, SIGKILL);
	waiter.join();
	int status = 0;
	waitpid(child, &status, 0);
	check(!raven::agent::held(child), "a task whose group was forgotten stayed registered");
	check(result == -1 && error == EINTR, "a wait for a task forgotten while it slept did not come back cut short");
}

// Runs the agent's ring routine from a copy of the agent's code, with R10 at the block, as a served stub calls it. The red zone below
// the stack pointer is left alone, for the call pushes there.
static void ring(const uint8_t *code, uint64_t *block)
{
	const uint8_t *const routine = code + raven::agent::ring();
	asm volatile("mov %[block], %%r10\n\tsub $128, %%rsp\n\tcall *%[routine]\n\tadd $128, %%rsp"
		: : [block] "r"(block), [routine] "r"(routine) : "rax", "r10", "r11", "memory");
}

static void bell_rings(const uint8_t *code)
{
	const pid_t child = fork();
	check(child >= 0, "cannot start a task to wait for");
	if (child == 0) {
		pause();
		_exit(0);
	}
	std::vector<uint64_t> words(512), served(512);
	raven::agent::Task task;
	task.task = child;
	task.group = child;
	task.process = child;
	task.block = words.data();
	raven::agent::hold(task);
	auto *const bell = reinterpret_cast<uint32_t *>(&served[20]);
	// Rung before the wait: the wait does not sleep.
	served[20] = 1;
	ring(code, served.data());
	check(served[20] == 0, "the ring routine left the bell up");
	int status = 0;
	check(raven::agent::wait(child, &status, 0, bell) == -1 && errno == EINTR, "a wait whose bell had rung did not come back cut short");
	// Rung while the wait sleeps: the wait comes back well before its slice of 10 ms ends.
	std::vector<std::chrono::steady_clock::duration> delays;
	for (int round = 0; round < 15; ++round) {
		served[20] = 1;
		std::atomic<bool> waiting = false;
		pid_t result = 0;
		int error = 0;
		std::chrono::steady_clock::time_point woken;
		std::thread waiter([&] {
			int waited = 0;
			waiting = true;
			result = raven::agent::wait(child, &waited, 0, bell);
			error = errno;
			woken = std::chrono::steady_clock::now();
		});
		while (!waiting)
			std::this_thread::yield();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		const auto rung = std::chrono::steady_clock::now();
		ring(code, served.data());
		waiter.join();
		check(result == -1 && error == EINTR, "a wait whose bell rang did not come back cut short");
		delays.push_back(woken - rung);
	}
	std::sort(delays.begin(), delays.end());
	check(delays[delays.size() / 2] < std::chrono::milliseconds(5), "the bell did not wake the wait before its slice ended");
	raven::agent::release_group(child);
	kill(child, SIGKILL);
	waitpid(child, &status, 0);
}

// A task stopped with the frame Linux builds on a processor without XSAVE: the 512 bytes of FXSAVE at the top of the alternate stack and
// the context 960 bytes below it. Its registers are read and written as those of any other.
static void fxsave_frame()
{
	const pid_t child = fork();
	check(child >= 0, "cannot start a task to stop");
	if (child == 0) {
		pause();
		_exit(0);
	}
	std::vector<uint64_t> words(512), stack(raven::agent::stack_size / 8);
	constexpr uint64_t guest = 0x10000, top = guest + raven::agent::stack_size, instruction = 0x123456789aULL, marker = 0xfedcba9876543210ULL;
	const auto bytes = reinterpret_cast<uint8_t *>(stack.data());
	const uint64_t context = top - 960, vectors = top - 512, information = top - 656;
	const uint64_t selectors = 0x33;
	std::memcpy(bytes + (context - guest) + offsetof(ucontext_t, uc_mcontext.gregs) + REG_RIP * 8, &instruction, 8);
	std::memcpy(bytes + (context - guest) + offsetof(ucontext_t, uc_mcontext.gregs) + REG_CSGSFS * 8, &selectors, 8);
	std::memcpy(bytes + (context - guest) + offsetof(ucontext_t, uc_mcontext.fpregs), &vectors, 8);
	constexpr size_t xmm15 = offsetof(user_fpregs_struct, xmm_space) + 15 * 16;
	std::memcpy(bytes + (vectors - guest) + xmm15, &marker, 8);
	words[raven::agent::state] = raven::agent::posted;
	words[raven::agent::signal] = SIGTRAP;
	words[raven::agent::information] = information;
	words[raven::agent::context] = context;
	raven::agent::Task task;
	task.task = child;
	task.group = child;
	task.process = child;
	task.block = words.data();
	task.stack = bytes;
	task.stack_guest = guest;
	task.xstate_size = sizeof(user_fpregs_struct);
	raven::agent::hold(task);
	int status = 0;
	check(raven::agent::wait(child, &status, 0) == child && WIFSTOPPED(status) && WSTOPSIG(status) == SIGTRAP, "the posted stop was not seen");
	user_regs_struct registers{};
	check(raven::agent::request(PTRACE_GETREGS, child, nullptr, &registers) == 0 && registers.rip == instruction,
		"the registers of a frame with the FXSAVE state alone were not read");
	user_fpregs_struct state{};
	uint64_t seen = 0;
	check(raven::agent::request(PTRACE_GETFPREGS, child, nullptr, &state) == 0, "the FXSAVE state of a frame was not read");
	std::memcpy(&seen, reinterpret_cast<uint8_t *>(&state) + xmm15, 8);
	check(seen == marker, "the FXSAVE state of a frame lost XMM15");
	const uint64_t changed = ~marker;
	std::memcpy(reinterpret_cast<uint8_t *>(&state) + xmm15, &changed, 8);
	registers.rip = instruction + 1;
	check(raven::agent::request(PTRACE_SETFPREGS, child, nullptr, &state) == 0 &&
		raven::agent::request(PTRACE_SETREGS, child, nullptr, &registers) == 0, "a frame with the FXSAVE state alone was not written");
	uint64_t written = 0;
	std::memcpy(&seen, bytes + (vectors - guest) + xmm15, 8);
	std::memcpy(&written, bytes + (context - guest) + offsetof(ucontext_t, uc_mcontext.gregs) + REG_RIP * 8, 8);
	check(seen == changed && written == instruction + 1, "the frame does not hold what was written to it");
	raven::agent::release_group(child);
	kill(child, SIGKILL);
	waitpid(child, &status, 0);
}

int main()
{
	try {
		for (int round = 0; round < 20; ++round)
			forgotten_while_waiting();
		fxsave_frame();
		if (raven::agent::bells()) {
			const auto code = raven::agent::code();
			void *const page = mmap(nullptr, code.size(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
			check(page != MAP_FAILED, "cannot map the agent's code");
			std::memcpy(page, code.data(), code.size());
			check(mprotect(page, code.size(), PROT_READ | PROT_EXEC) == 0, "cannot run the agent's code");
			bell_rings(static_cast<const uint8_t *>(page));
			munmap(page, code.size());
		} else {
			std::cout << "the kernel has no futex_waitv: the bell is not rung\n";
		}
	} catch (const std::exception &failure) {
		std::cerr << failure.what() << '\n';
		return 1;
	}
	std::cout << "the agent's table of tasks outlives forgetting while threads wait, and a frame with the FXSAVE state alone is served\n";
	return 0;
}

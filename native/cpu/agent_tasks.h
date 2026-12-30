#pragma once

#include "agent_context.h"
#include "linux_fault.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <sys/ptrace.h>
#include <sys/types.h>

// Guest tasks handed to the agent: they run untraced, and what used to stop them for ptrace stops them in the agent's handler
// instead (see agent.S). The runtime keeps driving them with ptrace's requests, waits and interrupts; for a task held here these go
// to the agent over the task's block, for any other task to the kernel. The runtime's handling of a stop is the same either way.

namespace raven::agent {

void note(int task, const char *what, long value = 0);
void tell(int task, const char *why);

// The signal the runtime interrupts a handed-over task with, as it stops a traced one with SIGSTOP; its stop reads as SIGSTOP.
constexpr int interrupt_signal = 64;
// The signal that ends one held thread of the guest's process alone: the threads share one process, where any fatal signal ends all.
constexpr int exit_signal = 63;
// The word of a task's block whose first byte is its selector for Syscall User Dispatch.
constexpr size_t dispatch_selector = 407;

// The selector guest code had as it stopped, and where it stopped.
struct GuestSelector {
	uint8_t selector = 0;
	uint64_t stop = 0;
};

struct Task {
	pid_t task = 0;
	// The thread group the task belongs to, and whether the task leads it (a child of the runtime's, whose end waitpid reports).
	pid_t group = 0;
	// The guest's process group, which every task of the guest stays in and which ends with the guest.
	pid_t process = 0;
	uint64_t *block = nullptr;
	// The alternate signal stack, as the runtime and the guest see it.
	uint8_t *stack = nullptr;
	uint64_t stack_guest = 0;
	// The agent's routine that rings a host thread's bell (see agent.S), as the guest sees it.
	uint64_t ring = 0;
	Segments segments;
	// The size of the extended state as ptrace gives it, learned while the task was traced. A signal frame may carry less (the
	// components the task has not been allowed); the rest reads as the components' initial state.
	size_t xstate_size = 0;
	bool running = false;
	// Whether guest code ran toward the last stop, and the selector the guest had at the last stop in guest code and where that was:
	// Linux code the guest runs lets its own system calls through (see linux_side.h), and goes on so where it stopped.
	bool emulated = false;
	GuestSelector guest;
	// The system call a SIGSYS stop turned away, as orig_rax reads it; -1 for any other stop.
	int64_t call = -1;
};

// Requests for `task` go to the agent from now on; the task is running toward its next stop in the handler.
void hold(const Task &task);
// Forgets every task of the thread group or of the guest's process group, which has ended.
void release_group(pid_t group);
bool held(pid_t task);
// A held task's block; null for any other task.
uint64_t *block_of(pid_t task);

// The selector a held task's guest code had at its last stop, which a guest thread that shares its task with others keeps while they
// run and gives back as it goes on; nothing for any other task.
GuestSelector guest_selector(pid_t task);
void set_guest_selector(pid_t task, GuestSelector guest);

// ptrace(2) for any task.
long request(enum __ptrace_request operation, pid_t task, void *address, void *data);
// waitpid(2) for any task. A held task's stop reads as a traced one's: a turned-away system call as SIGTRAP | 0x80, the interrupt as
// SIGSTOP, anything else as its signal.
// A wait that blocks for a held task can also end at a bell: a word the guest clears from 1 and wakes (see raven_agent_ring in agent.S)
// when it leaves a call for its host thread, which then comes back cut short (EINTR) to look at the call. The bell needs futex_waitv;
// without it, or for any other task, the bell is not rung and the wait is the plain one.
pid_t wait(pid_t task, int *status, int options, uint32_t *bell = nullptr);
// Whether the kernel can wait on a held task's stop and a bell at once.
bool bells();
// The guest address of the routine a held task's stub rings its host thread's bell with; 0 for any other task.
uint64_t ring(pid_t task);
// Interrupts a running task, which then stops as wait reports: SIGSTOP for a traced one, interrupt_signal for a held one.
int interrupt(pid_t task);
// Ends a task: a held thread of the guest's process alone, as it leaves by itself, and any other task with SIGKILL.
int end(pid_t task);
// Whether a held task has stopped, so wait would not block.
bool stopped(pid_t task);
// The processor's account of the exception a held task stopped at, from its signal frame; nothing for any other task.
std::optional<ProcessorTrap> processor_trap(pid_t task);
// Whether a held task stands at a stop that was read already and nothing resumed it since: it stays there until it is resumed.
bool stop_read(pid_t task);
// The word a held task's handler sets to posted (agent.h) as the task stops, for a loop that looks at it many times; null for any
// other task.
const uint32_t *stop_word(pid_t task);

}

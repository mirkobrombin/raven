#include "native_cpu.h"
#include "cpu/linux_side.h"
#include "cpu/side_memory.h"
#include "agent.h"
#include "agent_tasks.h"
#include "served_queue.h"
#include "served_stub.h"
#include "spin.h"
#include "call_cycles.h"
#include "nt/warm_host.h"
#include "nt/runtime_profile.h"
#include <cstddef>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <fstream>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <elf.h>
#include <fcntl.h>
#include <functional>
#include <csignal>
#include <ctime>
#include <linux/futex.h>
#include <mutex>
#include <new>
#include <condition_variable>
#include <deque>
#include <sched.h>
#include <map>
#include <set>
#include <optional>
#include <signal.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/user.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <thread>
#include <execinfo.h>
#include <unistd.h>

namespace raven {

// A system call made in the guest that the kernel answered with an error number.
struct GuestCallRefused : std::runtime_error {
	GuestCallRefused(const char *caller, int number) : std::runtime_error(std::string(caller) + " syscall: " + std::strerror(number)), error(number) {}
	int error;
};

// Parallel guests are served by one host thread per guest thread, each tracing its own task; RAVEN_COROUTINE_HOST=1 keeps the older
// host, where one thread serves every task and switches between coroutines.
bool threaded_host()
{
	static const bool threaded = !std::getenv("RAVEN_COROUTINE_HOST");
	return threaded;
}

// The API the runtime handled last, named when a call is left without its answer.
extern thread_local const char *api_in_progress;

// The registers of the stopped guest, read once per stop: serving one call read them several times, and each read is a system call.
// Anything that can change them (writing them, resuming the guest, the guest stopping again) drops the copy.
static thread_local pid_t registers_of = -1;
static thread_local user_regs_struct cached_registers;

static void forget_registers()
{
	registers_of = -1;
}

// A call the guest left in its thread's block and waits for inside its stub, without having stopped: the host thread that serves it
// answers in the block. The task is stopped only for work that needs it stopped, and then stands at the stub's own breakpoint, as if
// it had made the call without the block (see NativeProcess::settle_call). `held` tells that the task is stopped inside the stub.
struct WaitingCall {
	NativeProcess *process = nullptr;
	pid_t task = 0;
	uint64_t *block = nullptr;
	uint64_t trap = 0, stack = 0;
	std::array<uint64_t, 4> words{}, floats{};
	bool answered = false, held = false;
	// A function the guest ran inside the stub meanwhile left the argument registers changed.
	bool ran = false;
	// When the runtime saw the call (see CallCycles).
	uint64_t seen = 0;
};
static thread_local WaitingCall waiting;

// A guest that waits in a stub runs a function for the runtime there and goes back to waiting: a callback of the call it waits for, or a
// short routine of the runtime's own. The request is left in the thread's block from `request_slot` on (the stub, the function and then
// its result, twelve arguments), with the address of the routine that carries it out at `request_routine`; the stub goes there when
// it finds 3 where it finds 0 for an answer. The calls whose callbacks run are kept here, innermost last, each with the nesting of the
// callbacks it made.
static constexpr size_t request_slot = 300, request_routine = 320, request_arguments = 12;
static constexpr uint64_t stub_callback = 0x5256535455424342ULL;
struct OuterCall {
	WaitingCall call;
	size_t depth = 0;
};
static thread_local std::vector<OuterCall> outer_calls;
// Whether the next resumption gives the block up for a request rather than an answer.
static thread_local bool requesting = false;
// A task stopped inside its stub before its host thread took the call up.
static thread_local bool held_in_stub = false;
// The state of the guest thread the calling host thread last loaded (see NativeProcess::load_thread), and the process it is one of.
// Each host thread keeps its own, so a thread that does not hold the runtime's turn still finds its own task, call and callbacks, and a
// thread that takes the turn changes no other thread's.
struct ThreadSlot {
	uint64_t process = 0;
	NativeThreadState state;
};
static thread_local ThreadSlot slot;
static std::atomic<uint64_t> process_ids{0};

static void trace(enum __ptrace_request operation, pid_t child, void *data = nullptr)
{
	if (waiting.task && waiting.task == child)
		waiting.process->settle_call();
	if (operation == PTRACE_GETREGS && registers_of == child) {
		std::memcpy(data, &cached_registers, sizeof cached_registers);
		return;
	}
	if (operation != PTRACE_GETREGS && operation != PTRACE_GETSIGINFO && operation != PTRACE_GETREGSET && operation != PTRACE_PEEKTEXT &&
		operation != PTRACE_PEEKDATA && operation != PTRACE_PEEKUSER)
		forget_registers();
	if (agent::request(operation, child, nullptr, data) == -1) {
		const int failure = errno;
		if (std::getenv("RAVEN_BACKTRACE")) {
			void *frames[32];
			std::fprintf(stderr, "ptrace request %d on %d failed: %s\n", int(operation), int(child), std::strerror(failure));
			backtrace_symbols_fd(frames, backtrace(frames, 32), 2);
		}
		throw std::runtime_error("native ptrace: " + std::string(std::strerror(failure)));
	}
	if (operation == PTRACE_GETREGS) {
		std::memcpy(&cached_registers, data, sizeof cached_registers);
		registers_of = child;
	}
}

class NativeChild {
public:
	NativeChild(std::span<const int> image_fds, const std::string &bootstrap, std::chrono::milliseconds timeout);
	~NativeChild();
	NativeChild(const NativeChild &) = delete;
	NativeChild &operator=(const NativeChild &) = delete;
	// The task the calling host thread works with: with a task for each guest thread (enable_parallel), the task of the guest thread the
	// host thread is bound to, the one every host thread shares otherwise. -1 once the process is gone.
	pid_t pid() const;
	void set_pid(pid_t task);
	// The process is gone: no host thread finds a task any more.
	void end();
	// The process the child serves, whose bound host threads take their own task.
	uint64_t owner = 0;
	uint64_t gate = 0, batch_gate = 0;
	// The guest with the host's C library (bootstrap_linux.c): its table of functions, and the thread pointer its C library gave the
	// first task. Both 0 for the guest without one.
	uint64_t linux_side = 0;
	// `served` is polled while the guest runs: calls the guest makes without stopping are answered there.
	int wait(const std::function<bool()> *served = nullptr);
	// Set to 1 while the wait sleeps, for the stubs of a 32-bit guest (see raven_served_calls32).
	uint64_t *bell = nullptr;
	uint64_t syscall(uint64_t number, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0,
		uint64_t a4 = 0, uint64_t a5 = 0, uint64_t a6 = 0);
	// Runs the runtime's own 64-bit code from `entry` with RAX and the argument registers of a system call set, until it stops on its
	// breakpoint at `trap`; the result is RAX there, and an error number in it throws.
	uint64_t run_owned(uint64_t entry, uint64_t trap, uint64_t number, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0,
		uint64_t a4 = 0, uint64_t a5 = 0, uint64_t a6 = 0);
	// System calls made one after the other in a single stop of the guest, through the batch gate of the bootstrap: each the number and
	// six arguments. Their results, in order; the first that fails throws, and none after it is made.
	std::vector<uint64_t> syscalls(std::span<const std::array<uint64_t, 7>> calls);
	void stop();
	void send_descriptor(int descriptor);
	int descriptor_socket() const { return guest_channel; }
	// The guest's process group, led by its first task.
	pid_t process_group() const { return group; }
	void set_timeout(std::chrono::milliseconds timeout);
	void set_deadline(std::chrono::steady_clock::time_point end) { deadline = end; }
	void enable_parallel();
	pid_t clone_task(uint64_t stack);
	bool take_stop(pid_t task, int &status);
	void stop_task(pid_t task);
	void pause_task();
	int execution_descriptor() const { return execution_wake; }
	// Whether any task has a stop the runtime has not taken yet.
	bool stops_queued() const { return queued_stops.load(std::memory_order_acquire) > 0; }
	void drain_execution();
	// While a slice is set, wait() returns -2 once it has passed without the guest stopping.
	void set_slice(std::chrono::steady_clock::duration slice) { slice_end = std::chrono::steady_clock::now() + slice; }
	// Sets a slice that ends at `end` unless one is already running.
	void ensure_slice(std::chrono::steady_clock::time_point end)
	{
		if (!slice_end)
			slice_end = end;
	}
	void clear_slice() { slice_end.reset(); }

private:
	pid_t shared_pid = -1;
	std::atomic<bool> ended{false};
	pid_t *own_pid() const;
	int host_channel = -1, guest_channel = -1;
	std::chrono::steady_clock::time_point deadline;
	std::optional<std::chrono::steady_clock::time_point> slice_end;
	pid_t group = -1;
	int execution_wake = -1;
	std::thread events;
	std::mutex events_mutex;
	std::condition_variable events_ready;
	std::map<pid_t, std::deque<int>> stops;
	std::atomic<uint64_t> stops_generation{0};
	std::atomic<int64_t> queued_stops{0};
	uint64_t missed_generation = UINT64_MAX;
	pid_t missed_task = -1;
	std::set<pid_t> tasks;
	bool events_ended = false;
};

pid_t *NativeChild::own_pid() const
{
	return execution_wake >= 0 && owner && slot.process == owner ? &slot.state.task : nullptr;
}

pid_t NativeChild::pid() const
{
	if (ended.load(std::memory_order_acquire))
		return -1;
	const pid_t *own = own_pid();
	return own ? *own : shared_pid;
}

void NativeChild::set_pid(pid_t task)
{
	if (pid_t *own = own_pid())
		*own = task;
	else
		shared_pid = task;
}

void NativeChild::end()
{
	shared_pid = -1;
	ended.store(true, std::memory_order_release);
}

// Starts the program `path` in a process group of its own, traced, with the descriptors it is handed. The new process borrows this one's
// memory until it has become the program: copying the map of a runtime that holds a whole registry takes longer than the rest of its birth.
// Signals wait meanwhile, as a handler that ran in it would change what it borrows.
[[gnu::noinline]] static pid_t start_guest(const char *path, int host_channel, int guest_channel, std::span<const int> image_fds)
{
	sigset_t every, previous;
	sigfillset(&every);
	pthread_sigmask(SIG_SETMASK, &every, &previous);
	const pid_t child = vfork();
	if (child != 0) {
		pthread_sigmask(SIG_SETMASK, &previous, nullptr);
		return child;
	}
	if (setpgid(0, 0) == -1)
		_exit(126);
	close(host_channel);
	if (fcntl(guest_channel, F_SETFD, 0) == -1)
		_exit(126);
	for (const int fd : image_fds)
		if (fcntl(fd, F_SETFD, 0) == -1)
			_exit(126);
	if (ptrace(PTRACE_TRACEME, 0, nullptr, nullptr) == -1)
		_exit(126);
	pthread_sigmask(SIG_SETMASK, &previous, nullptr);
	execl(path, path, static_cast<char *>(nullptr));
	_exit(127);
}

NativeChild::NativeChild(std::span<const int> image_fds, const std::string &bootstrap, std::chrono::milliseconds timeout)
	: deadline(std::chrono::steady_clock::now() + timeout)
{
	const char *path = bootstrap.c_str();
	int channel[2];
	if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, channel) == -1)
		throw std::runtime_error("cannot create native descriptor channel");
	host_channel = channel[0];
	guest_channel = channel[1];
	set_pid(start_guest(path, host_channel, guest_channel, image_fds));
	if (pid() == -1) {
		close(guest_channel);
		stop();
		throw std::runtime_error("cannot fork native guest");
	}
	close(guest_channel);
	group = pid();
	try {
		int status = wait();
		if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP)
			throw std::runtime_error("native bootstrap did not stop after exec");
		trace(PTRACE_SETOPTIONS, pid(), reinterpret_cast<void *>(PTRACE_O_EXITKILL | PTRACE_O_TRACESYSGOOD));
		trace(PTRACE_CONT, pid());
		status = wait();
		if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP)
			throw std::runtime_error("native bootstrap did not reach setup trap");
		user_regs_struct registers{};
		trace(PTRACE_GETREGS, pid(), &registers);
		gate = registers.rip - 1;
		linux_side = registers.rdi;
		errno = 0;
		const long code = agent::request(PTRACE_PEEKTEXT, pid(), reinterpret_cast<void *>(gate), nullptr);
		if ((code == -1 && errno != 0) || (static_cast<uint64_t>(code) & 0xffffffff) != 0xcc050fcc)
			throw std::runtime_error("native bootstrap syscall gate is invalid");
		// The batch gate follows the gate's UD2 and begins with mov %rdi, %rbx.
		errno = 0;
		const long batch_code = agent::request(PTRACE_PEEKTEXT, pid(), reinterpret_cast<void *>(gate + 6), nullptr);
		if ((batch_code != -1 || errno == 0) && (static_cast<uint64_t>(batch_code) & 0xffffff) == 0xfb8948)
			batch_gate = gate + 6;
	} catch (...) {
		stop();
		throw;
	}
}

NativeChild::~NativeChild()
{
	stop();
}

void NativeChild::set_timeout(std::chrono::milliseconds timeout)
{
	if (timeout.count() <= 0)
		throw std::runtime_error("native execution requires a positive timeout");
	deadline = std::chrono::steady_clock::now() + timeout;
}

void NativeChild::enable_parallel()
{
	trace(PTRACE_SETOPTIONS, pid(), reinterpret_cast<void *>(PTRACE_O_EXITKILL | PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACECLONE | PTRACE_O_TRACESECCOMP));
	execution_wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (execution_wake < 0)
		throw std::runtime_error("cannot create native execution wake descriptor");
	tasks.insert(pid());
	// Each host thread waits for the stops of its own task: a thread reaping every task's stops would take them from their tracers.
	if (threaded_host())
		return;
	// Only this guest's process group is reaped here; host processes launched for other Windows processes keep their own waiters.
	events = std::thread([this] {
		for (;;) {
			int status = 0;
			const pid_t task = waitpid(-group, &status, __WALL);
			if (task == -1 && errno == EINTR)
				continue;
			{
				std::lock_guard lock(events_mutex);
				if (task > 0) {
					stops[task].push_back(status);
					queued_stops.fetch_add(1, std::memory_order_release);
					if (WIFEXITED(status) || WIFSIGNALED(status))
						tasks.erase(task);
				} else
					events_ended = true;
				stops_generation.fetch_add(1, std::memory_order_release);
			}
			events_ready.notify_all();
			const uint64_t one = 1;
			[[maybe_unused]] const auto written = write(execution_wake, &one, sizeof one);
			if (task <= 0)
				return;
		}
	});
}

bool NativeChild::take_stop(pid_t task, int &status)
{
	// Only the runtime probes the queue; a missed task stays empty until a stop or the stream's end is published.
	if (task == missed_task && stops_generation.load(std::memory_order_acquire) == missed_generation)
		return false;
	std::lock_guard lock(events_mutex);
	const auto found = stops.find(task);
	if (found == stops.end()) {
		if (events_ended)
			throw std::runtime_error("native execution event stream ended");
		missed_task = task;
		missed_generation = stops_generation.load(std::memory_order_relaxed);
		return false;
	}
	status = found->second.front();
	found->second.pop_front();
	queued_stops.fetch_sub(1, std::memory_order_release);
	if (found->second.empty())
		stops.erase(found);
	return true;
}

void NativeChild::drain_execution()
{
	uint64_t count;
	while (execution_wake >= 0 && read(execution_wake, &count, sizeof count) > 0) {}
}

pid_t NativeChild::clone_task(uint64_t stack)
{
	user_regs_struct saved{}, registers{};
	trace(PTRACE_GETREGS, pid(), &saved);
	registers = saved;
	registers.rip = gate + 1;
	registers.cs = 0x33;
	registers.ss = 0x2b;
	registers.rax = SYS_clone;
	registers.orig_rax = uint64_t(-1);
	// Task termination belongs to the tracer; it must not deliver SIGCHLD into another guest thread.
	registers.rdi = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SYSVSEM;
	registers.rsi = stack;
	registers.rdx = registers.r10 = registers.r8 = 0;
	trace(PTRACE_SETREGS, pid(), &registers);
	trace(PTRACE_CONT, pid());
	const int event = wait();
	if (!WIFSTOPPED(event) || (event >> 16) != PTRACE_EVENT_CLONE)
		throw std::runtime_error("native thread creation did not report its task");
	unsigned long task = 0;
	trace(PTRACE_GETEVENTMSG, pid(), &task);
	{
		std::lock_guard lock(events_mutex);
		tasks.insert(pid_t(task));
	}
	const pid_t caller = pid();
	set_pid(pid_t(task));
	const int created = wait();
	set_pid(caller);
	// A task that was seized, as one a host thread took over, starts its clones in an event stop rather than with a SIGSTOP.
	if (!WIFSTOPPED(created) || (WSTOPSIG(created) != SIGSTOP && (created >> 16) != PTRACE_EVENT_STOP))
		throw std::runtime_error("new native task was not stopped before execution");
	trace(PTRACE_CONT, pid());
	const int finished = wait();
	trace(PTRACE_GETREGS, pid(), &registers);
	if (!WIFSTOPPED(finished) || WSTOPSIG(finished) != SIGTRAP || registers.rip != gate + 4)
		throw std::runtime_error("native thread creation did not finish at its gate");
	trace(PTRACE_SETREGS, pid(), &saved);
	// The task outlives the process it was cloned from, so it is no longer a descendant of the runtime: it names the runtime as the one
	// allowed to trace it, which the host thread that serves it needs to take it over.
	if (threaded_host()) {
		const pid_t caller = pid();
		set_pid(pid_t(task));
		try {
			syscall(SYS_prctl, PR_SET_PTRACER, uint64_t(getpid()));
		} catch (...) {
			set_pid(caller);
			throw;
		}
		set_pid(caller);
	}
	return pid_t(task);
}

void NativeChild::stop_task(pid_t task)
{
	if (task <= 0)
		return;
	// The host thread that traces the task reaps it.
	if (!events.joinable()) {
		kill(task, SIGKILL);
		return;
	}
	std::unique_lock lock(events_mutex);
	if (tasks.contains(task)) {
		kill(task, SIGKILL);
		events_ready.wait(lock, [&] { return events_ended || !tasks.contains(task); });
	}
	if (const auto found = stops.find(task); found != stops.end())
		queued_stops.fetch_sub(int64_t(found->second.size()), std::memory_order_release);
	stops.erase(task);
}

void NativeChild::pause_task()
{
	if (pid() <= 0)
		throw std::runtime_error("native task has no live process");
	user_regs_struct registers{};
	if (agent::request(PTRACE_GETREGS, pid(), nullptr, &registers) == 0)
		return;
	// A task that is not stopped for this process reads as ESRCH; any other failure, or a task that is gone, is named with its cause.
	if (errno != ESRCH)
		throw std::runtime_error("cannot interrupt native task " + std::to_string(pid()) + ": " + std::strerror(errno));
	if (agent::interrupt(pid()) != 0)
		throw std::runtime_error("cannot interrupt native task " + std::to_string(pid()) + ", which is gone: " + std::strerror(errno));
	set_timeout(std::chrono::seconds(2));
	const int status = wait();
	if (!WIFSTOPPED(status))
		throw std::runtime_error("native task ended while being suspended");
	if (WSTOPSIG(status) != SIGSTOP) {
		// Its own trap won the race. Drain our pending signal without losing the trap or its fault information.
		siginfo_t info{};
		trace(PTRACE_GETSIGINFO, pid(), &info);
		trace(PTRACE_SYSEMU, pid());
		const int interrupted = wait();
		if (!WIFSTOPPED(interrupted) || WSTOPSIG(interrupted) != SIGSTOP)
			throw std::runtime_error("native task did not receive its suspend interrupt");
		trace(PTRACE_SETSIGINFO, pid(), &info);
	}
	std::lock_guard lock(events_mutex);
	stops[pid()].push_front(status);
	queued_stops.fetch_add(1, std::memory_order_release);
	stops_generation.fetch_add(1, std::memory_order_release);
}

void NativeChild::stop()
{
	if (events.joinable()) {
		kill(-group, SIGKILL);
		events.join();
		end();
	}
	if (execution_wake >= 0) {
		close(execution_wake);
		execution_wake = -1;
	}
	if (host_channel != -1) {
		close(host_channel);
		host_channel = -1;
	}
	if (pid() == -1)
		return;
	// Each task has a host thread of its own then: they all go with the process. A host thread reaps its task when its thread ends, but
	// the memory task and those of threads still running at the end have none left to: all that remain of the group are reaped here.
	if (threaded_host() && group > 0) {
		kill(-group, SIGKILL);
		// Other threads of the runtime reap tasks of the group as well (a host thread its own task as its thread ends), and a waitpid
		// that sleeps for a task another thread then reaps is not woken: it would sleep on with nothing left to wait for. The group is
		// waited for without sleeping in the kernel, until none of its tasks is left: a small program's are gone in a tenth of a
		// millisecond, one with much memory takes longer.
		for (long pause_time = 50'000;; pause_time = std::min(pause_time * 2, 1'000'000L)) {
			int status = 0;
			const pid_t reaped = waitpid(-group, &status, __WALL | WNOHANG);
			if (reaped > 0 || (reaped == -1 && errno == EINTR))
				continue;
			if (reaped == -1)
				break;
			const timespec pause{0, pause_time};
			nanosleep(&pause, nullptr);
		}
		agent::release_group(group);
		forget_registers();
		end();
		return;
	}
	kill(pid(), SIGKILL);
	int status = 0;
	while (agent::wait(pid(), &status, 0) == -1 && errno == EINTR) {}
	agent::release_group(group);
	forget_registers();
	end();
}

void NativeChild::send_descriptor(int descriptor)
{
	char byte = 1;
	iovec vector{&byte, 1};
	alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
	msghdr message{};
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof control;
	auto *header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(sizeof(int));
	std::memcpy(CMSG_DATA(header), &descriptor, sizeof descriptor);
	ssize_t sent;
	do { sent = sendmsg(host_channel, &message, MSG_NOSIGNAL | MSG_DONTWAIT); } while (sent == -1 && errno == EINTR);
	if (sent != 1)
		throw std::runtime_error("cannot send native mapping descriptor");
}

// Whether the guest sleeps inside the kernel while it runs its own code. Its system calls all stop for the runtime, so such a sleep holds
// it within one instruction: a locked access that splits a cache line, which Linux delays by several milliseconds and drops when a signal
// arrives meanwhile, to start it over.
static bool held_in_kernel(pid_t pid)
{
	char path[32];
	std::snprintf(path, sizeof path, "/proc/%d/stat", pid);
	const int file = ::open(path, O_RDONLY | O_CLOEXEC);
	if (file < 0)
		return false;
	char text[512];
	const ssize_t length = ::read(file, text, sizeof text - 1);
	::close(file);
	if (length <= 0)
		return false;
	text[length] = 0;
	const char *name_end = std::strrchr(text, ')');
	return name_end && name_end[1] == ' ' && (name_end[2] == 'S' || name_end[2] == 'D');
}

// The tracer thread's wake-up while it is blocked waiting for the guest: a one-shot timer that interrupts waitpid with a signal whose
// handler does nothing. The timer is disarmed as soon as the wait returns and the signal is never blocked, so it cannot stay pending and
// interrupt anything else.
static void interrupt_wait(int) {}

static timer_t wait_timer()
{
	static thread_local std::optional<timer_t> timer;
	if (timer)
		return *timer;
	static std::once_flag installed;
	std::call_once(installed, [] {
		struct sigaction action{};
		action.sa_handler = interrupt_wait;
		sigemptyset(&action.sa_mask);
		if (sigaction(SIGRTMIN + 5, &action, nullptr) == -1)
			throw std::runtime_error("cannot install the guest wait alarm");
	});
	sigevent event{};
	event.sigev_notify = SIGEV_THREAD_ID;
	event.sigev_signo = SIGRTMIN + 5;
	event._sigev_un._tid = gettid();
	timer_t created;
	if (timer_create(CLOCK_MONOTONIC, &event, &created) == -1)
		throw std::runtime_error("cannot create the guest wait alarm");
	timer = created;
	return created;
}

int NativeChild::wait(const std::function<bool()> *served)
{
	if (events.joinable()) {
		std::unique_lock lock(events_mutex);
		if (!events_ready.wait_until(lock, deadline, [&] { return stops.contains(pid()) || events_ended; }))
			return -1;
		const auto found = stops.find(pid());
		if (found == stops.end())
			throw std::runtime_error("native execution event stream ended");
		const int status = found->second.front();
		found->second.pop_front();
		queued_stops.fetch_sub(1, std::memory_order_release);
		if (found->second.empty())
			stops.erase(found);
		forget_registers();
		return status;
	}
	// Guest code usually reaches its next trap within microseconds, so it is polled first; a guest that runs longer is waited for
	// asleep, which leaves the processor to it. Waiting asleep at once costs a wake-up on every stop, which a program that stops thousands
	// of times a second, as a game's graphics threads do, pays in frames. On a loaded machine a sleeping tracer is also woken late, so a
	// window that handles one input in a few hundred stops took seconds with a short poll; two thousand tries keep it within its frame.
	// A served call made meanwhile ends in a trap, which wakes the wait. A start prepared ahead of its request is in no hurry: it leaves
	// the processor to the starts that run.
	const unsigned patience = warm_waiting() ? 20 : 2000;
	unsigned polls = 0;
	for (;;) {
		// A guest that is being served keeps running, so it is as busy as one that just started; it never stops for its calls, so its
		// slice is looked at after each of them.
		if (served && (*served)()) {
			polls = 0;
			if (slice_end && std::chrono::steady_clock::now() >= *slice_end)
				return -2;
			continue;
		}
		int status = 0;
		pid_t result = agent::wait(pid(), &status, WNOHANG);
		if (result == 0) {
			const auto now = std::chrono::steady_clock::now();
			if (slice_end && now >= *slice_end)
				return -2;
			if (now >= deadline)
				return -1;
			if (++polls < patience)
				continue;
			const auto until = slice_end ? std::min(*slice_end, deadline) : deadline;
			const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(until - now).count();
			itimerspec alarm{};
			alarm.it_value.tv_sec = left / 1000000000;
			alarm.it_value.tv_nsec = left % 1000000000;
			const timer_t timer = wait_timer();
			timer_settime(timer, 0, &alarm, nullptr);
			if (served && bell)
				__atomic_store_n(bell, 1, __ATOMIC_SEQ_CST);
			result = agent::wait(pid(), &status, 0);
			if (served && bell)
				__atomic_store_n(bell, 0, __ATOMIC_SEQ_CST);
			const itimerspec off{};
			timer_settime(timer, 0, &off, nullptr);
		}
		if (result == pid()) {
			forget_registers();
			if (WIFEXITED(status) || WIFSIGNALED(status)) {
				if (std::getenv("RAVEN_TRACE_API"))
					std::cerr << "raven: native guest " << (WIFSIGNALED(status) ? "killed by signal " + std::to_string(WTERMSIG(status)) : "exited with " + std::to_string(WEXITSTATUS(status))) << '\n';
				end();
			}
			return status;
		}
		if (result == -1 && errno != EINTR)
			throw std::runtime_error("cannot wait for native guest");
	}
}

uint64_t NativeChild::syscall(uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3,
	uint64_t a4, uint64_t a5, uint64_t a6)
{
	return run_owned(gate + 1, gate + 3, number, a1, a2, a3, a4, a5, a6);
}

uint64_t NativeChild::run_owned(uint64_t entry, uint64_t trap, uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3,
	uint64_t a4, uint64_t a5, uint64_t a6)
{
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, pid(), &registers);
	registers.rip = entry;
	// The owned code is 64-bit; a compatibility-mode guest is switched out only while it runs.
	registers.cs = 0x33;
	registers.ss = 0x2b;
	registers.rax = number;
	registers.orig_rax = uint64_t(-1);
	registers.rdi = a1;
	registers.rsi = a2;
	registers.rdx = a3;
	registers.r10 = a4;
	registers.r8 = a5;
	registers.r9 = a6;
	trace(PTRACE_SETREGS, pid(), &registers);
	// PTRACE_CONT executes only this owned gate, never guest code. A slice left over from the last resume must not end this wait.
	clear_slice();
	trace(PTRACE_CONT, pid());
	const int status = wait();
	if (status == -1 || !WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP) {
		std::ostringstream detail;
		detail << "native syscall did not reach its trap (wait status 0x" << std::hex << status << ')';
		throw std::runtime_error(detail.str());
	}
	trace(PTRACE_GETREGS, pid(), &registers);
	if (registers.rip != trap + 1)
		throw std::runtime_error("native syscall stopped outside its gate");
	if (registers.rax >= uint64_t(-4095))
		throw GuestCallRefused("native", static_cast<int>(-registers.rax));
	return registers.rax;
}

std::vector<uint64_t> NativeChild::syscalls(std::span<const std::array<uint64_t, 7>> calls)
{
	std::vector<uint64_t> results;
	results.reserve(calls.size());
	// A bootstrap without the batch gate, or a call or two, makes them one by one.
	if (!batch_gate || calls.size() < 3) {
		for (const auto &call : calls)
			results.push_back(syscall(call[0], call[1], call[2], call[3], call[4], call[5], call[6]));
		return results;
	}
	const size_t bytes = calls.size() * sizeof calls[0];
	const size_t length = (bytes + 4095) & ~size_t(4095);
	const auto table = syscall(SYS_mmap, 0, length, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, uint64_t(-1));
	std::vector<std::array<uint64_t, 7>> done(calls.begin(), calls.end());
	const auto move = [&](bool write) {
		iovec local{done.data(), bytes}, remote{reinterpret_cast<void *>(table), bytes};
		const auto moved = write ? process_vm_writev(pid(), &local, 1, &remote, 1, 0) : process_vm_readv(pid(), &local, 1, &remote, 1, 0);
		if (moved != ssize_t(bytes))
			throw std::runtime_error("native syscall batch could not reach its table");
	};
	move(true);
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, pid(), &registers);
	registers.rip = batch_gate;
	registers.cs = 0x33;
	registers.ss = 0x2b;
	registers.orig_rax = uint64_t(-1);
	registers.rdi = table;
	registers.rsi = calls.size();
	trace(PTRACE_SETREGS, pid(), &registers);
	clear_slice();
	trace(PTRACE_CONT, pid());
	const int status = wait();
	if (status == -1 || !WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP)
		throw std::runtime_error("native syscall batch did not reach its trap");
	trace(PTRACE_GETREGS, pid(), &registers);
	if (registers.rip <= batch_gate || registers.rip > batch_gate + 64)
		throw std::runtime_error("native syscall batch stopped outside its gate");
	move(false);
	syscall(SYS_munmap, table, length);
	for (const auto &call : done) {
		if (call[0] >= uint64_t(-4095))
			throw GuestCallRefused("native", static_cast<int>(-call[0]));
		results.push_back(call[0]);
	}
	return results;
}

struct NativeProcess::State {
	std::unique_ptr<NativeChild> child;
	ProcessorProfile processor = host_processor_profile();
	pid_t memory_task = 0;
	uint64_t atomic_gate = 0;
	// The routine that carries out what a host thread asks of its guest waiting in a stub; zero when stubs cannot be asked.
	uint64_t request_gate = 0;
	// The agent (see start_agent): its code in the guest, its service thread's block as the runtime sees it and the thread's task.
	uint64_t agent_page = 0;
	// Where hand_descriptor builds the message the guest receives a descriptor with, mapped at its first use.
	uint64_t hand_scratch = 0;
	uint64_t *agent_service = nullptr;
	pid_t agent_task = 0;
	std::mutex agent_lock;
	// Whether the agent's signal handlers are installed.
	bool agent_handlers = false;
	// Whether guest tasks are in the agent's hands rather than traced (see the constructor).
	bool agent_holds = false;
	// The segment registers the service thread has and passes on, and the size ptrace gives the extended state.
	agent::Segments agent_segments;
	size_t agent_xstate = 0;
	// The guest's thread that ends it once the runtime ends.
	pid_t agent_warden = 0;
	// Every room for a task in the agent's hands, with the task it serves: 0 for none yet, -1 while one is being started.
	struct AgentSlot {
		AgentRoom room;
		pid_t task = 0;
	};
	std::vector<AgentSlot> agent_slots;
	// The runtime's system calls the service thread made in place of a stopped task.
	std::atomic<uint64_t> agent_calls{0};
	struct SharedView {
		void *host = MAP_FAILED;
		size_t size = 0;
		// Stands for the guest's private memory (a stack): what is discarded in it reads as zero again.
		bool private_pages = false;
		// The mapping belongs to someone else, such as the image a module was loaded from, which outlives the view.
		bool borrowed = false;
		// The part of the process's store its pages are in, which they go back to the system from (see share_memory).
		int store = -1;
		off_t offset = 0;
		~SharedView()
		{
			if (host == MAP_FAILED || borrowed)
				return;
			munmap(host, size);
			if (store >= 0)
				fallocate(store, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, offset, off_t(size));
		}
	};
	struct SharedFile {
		int descriptor = -1;
		~SharedFile() { if (descriptor >= 0) close(descriptor); }
	};
	static std::unique_ptr<SharedView> private_view(size_t size, SharedFile &file);
	// The file share_memory and map_shared_memory take their pages from, its descriptor in the guest and where the next view begins. The
	// guest holds the file too, and every view has a part of its own that is never used again: a view then takes the guest one system
	// call, where a file apiece takes five, and a thread has three. The file is as long as it may ever get, and holds only the pages that
	// were written. It outlives the views.
	static constexpr off_t longest_store = off_t(1) << 60;
	SharedFile store;
	uint64_t guest_store = UINT64_MAX;
	off_t store_end = 0;
	// Where the next view of a 64-bit guest goes (see map_view).
	static constexpr uint64_t first_view = 0x21000000000;
	uint64_t next_view = first_view;
	off_t store_part(size_t size);
	std::unique_ptr<SharedView> store_view(size_t size);
	std::map<uint64_t, std::unique_ptr<SharedView>> shared_views;
	void share_image(LoadedImage &image);
	// Guards what records the guest's memory (the mappings and allocations, the shared views and the served blocks among them, and the
	// API breakpoints in it): a host thread changes it beside the turn for the calls of its own thread (VirtualAlloc and VirtualFree)
	// while the turn reads and changes it. Held over a whole operation, including the guest's system calls it makes; recursive, as one
	// operation is built from others. Taken before agent_lock, never while waiting for another host thread.
	mutable std::recursive_mutex memory_lock;
	// The guest's own mappings by start address; they never overlap. A program such as a browser makes thousands of them, and every
	// read, write and protection change looks one up.
	std::map<uint64_t, ImageMapping> mappings;
	// Counts every change to the mappings, so that a reader can tell whether a protection it saw may have changed since.
	uint64_t mapping_changes = 0;
	std::vector<std::pair<uint64_t, uint64_t>> allocations;
	std::vector<std::pair<uint64_t, uint64_t>> image_allocations;
	// The blocks lend_memory gives again, by address and size: they are in `allocations` as well.
	std::vector<std::pair<uint64_t, uint64_t>> unlent;
	// The blocks return_shared_memory keeps for map_shared_memory, readable and writable and full of zeros.
	std::vector<std::pair<uint64_t, uint64_t>> spare_views;
	// The API breakpoints (see ApiTrap).
	std::map<uint64_t, ApiTrap> api_traps;
	// The traps stay with the process's memory when it ends (see leave_api_traps).
	bool traps_left = false;
	// Where add_api_trap put the last one: traps come by the thousand in rising order, and the next goes right after it.
	std::map<uint64_t, ApiTrap>::iterator last_trap = api_traps.end();
	// The guest page add_api_trap last read, for the traps next to each other that follow; cleared whenever guest memory changes.
	std::vector<uint8_t> trap_page;
	uint64_t trap_page_address = 0;
	NativeMode mode = NativeMode::x64;
	uint64_t return_gate = 0;
	uint32_t ldt_entries = 1;
	// A translated call: arguments and floating point arguments supplied by an adapter, and the result it left.
	// Time slicing of guest threads: how long one may run before another gets a turn, whether another could use one, and the hand-over.
	std::chrono::milliseconds slice{0};
	std::chrono::steady_clock::time_point slice_started = std::chrono::steady_clock::now();
	std::function<bool()> slice_wanted;
	std::function<void()> slice_yield;
	// Cumulative counters can be sampled between debugger attaches without tracing the guest's syscalls.
	uint64_t slice_interrupts = 0, slice_deferrals = 0, slice_yield_requests = 0;
	uint64_t served_calls = 0, served_waits = 0, served_yields = 0;
	bool served_declined = false;
	uint64_t queued_calls = 0;
	// How deep in guest callbacks the translated call was made: a callback the handler starts makes real calls of its own.
	// The first thread keeps its stack for the life of the process; other threads borrow stack_top while they run.
	uint64_t initial_stack_top = 0;
	uint64_t initial_stack_size = 1024 * 1024;
	// How the run ended when a host thread ended it for all (its time ran out): the others, finding their tasks gone, end with it.
	std::mutex ended_lock;
	std::optional<NativeResult> ended;
	// The guest's own system calls stop it through a seccomp filter instead of system call emulation: only those of the runtime's gate
	// run, every other one stops the guest before it runs, as emulation did.
	bool seccomp = false;
	// How a guest task is let run its own code: a system call it makes then stops it for the runtime instead of reaching the host,
	// by the filter where there is one. A task resumed any other way would make the host's system calls with the guest's numbers.
	__ptrace_request guest_resume() const { return seccomp ? PTRACE_CONT : PTRACE_SYSEMU; }
	size_t steps_left = 0;
	std::function<void(uint64_t)> step_sink;
	// Calls served while the guest runs: the block the guest's stubs fill, the handler, and whether one is being served now.
	uint64_t *served_block = nullptr;
	// Where the served stubs start, in order, and how many bytes each covers before its fallback trap.
	std::vector<uint64_t> served_stubs;
	std::vector<uint64_t> queued_stubs;
	// Walked at every synchronous served call, so it is kept flat.
	std::vector<std::pair<uint64_t, uint64_t *>> queued_blocks;
	// What draws the records a thread left in its block's ring; empty while the threads leave none.
	Drawing drawing;
	std::map<uint64_t *, uint64_t> served_owners;
	// Where the code the served exports of 32-bit providers share stands.
	std::vector<uint64_t> served_shared32;
	// The block every thread of a 32-bit guest that runs one thread at a time leaves its calls in; zero for any other guest.
	uint64_t served_guest32 = 0;
	std::vector<uint64_t> served_yield_traps;
	size_t served_stub_size = 0;
	// The breakpoint a stub reaches when it has waited too long for its answer.
	size_t served_wait_offset = 0;
	// The stubs of the calls a host thread answers for its own guest thread, in order; they are laid out as the served ones.
	std::vector<uint64_t> call_stubs;
	uint64_t call_answers = 0, call_settles = 0, call_waits = 0;
	std::function<void(uint64_t)> served_handler;
	std::function<void()> resume_hook;
	std::function<void(std::function<bool()>, std::chrono::steady_clock::time_point)> execution_wait;
	std::function<void(std::function<bool()>)> execution_turn;
	std::function<int(pid_t, std::chrono::steady_clock::time_point, const uint64_t *)> execution_park;
	std::function<std::optional<uint64_t>(uint64_t, const uint64_t *)> concurrent_served;
	std::function<std::optional<uint64_t>(uint64_t, const uint64_t *)> concurrent_queued;
	std::function<std::optional<uint64_t>(uint64_t, uint64_t, const uint64_t *)> concurrent_service;
	uint64_t service_landing = 0;
	std::function<bool()> poll_served;
	// Diagnostics: where the guest is found running, every sample_period.
	std::chrono::milliseconds sample_period{0};
	std::function<void(uint64_t)> sampler;
	// Where the stack arguments of the call being served start; they are read only when a handler asks for them.
	// The state of the guest thread the calling host thread loaded in this process, or the process's own for a host thread that loaded
	// none (before the first thread is loaded, or in a process run without threads).
	NativeThreadState &side() const
	{
		return slot.process == id ? slot.state : own;
	}
	mutable NativeThreadState own;
	const uint64_t id = ++process_ids;
	void require_stopped() const;
	void require_memory() const;
	bool covers(uint64_t address, size_t size, int protection) const;
	// Whether the range is none of the guest's own mappings, in a guest whose Linux side makes mappings the runtime does not see.
	bool beyond(uint64_t address, size_t size) const;
	uint8_t *shared_memory(uint64_t address, size_t &size) const;
	// The served block of the thread whose TEB is at `teb`, where it stamps its system calls with RAVEN_CYCLES; null for one without.
	uint64_t *served_block_of(uint64_t teb) const
	{
		std::lock_guard memory(memory_lock);
		const auto found = std::find_if(served_owners.begin(), served_owners.end(), [teb](const auto &owner) { return owner.second == teb; });
		return found == served_owners.end() ? nullptr : found->first;
	}
	uint8_t *shared_alone(uint64_t address, size_t size, int protection) const;
	pid_t memory_reader() const;
	uint64_t limit() const { return mode == NativeMode::x86 ? 0x100000000ULL : 0x800000000000ULL; }
};

uint8_t *NativeProcess::State::shared_memory(uint64_t address, size_t &size) const
{
	std::lock_guard memory(memory_lock);
	const auto after = shared_views.upper_bound(address);
	if (after != shared_views.begin()) {
		const auto &view = *std::prev(after);
		if (address - view.first < view.second->size) {
			const auto offset = size_t(address - view.first);
			size = std::min(size, view.second->size - offset);
			return static_cast<uint8_t *>(view.second->host) + offset;
		}
	}
	if (after != shared_views.end())
		size = std::min(size, size_t(after->first - address));
	return nullptr;
}

// Memory both sides map, for a host thread without the turn that holds memory_lock: all of it within one view and open to `protection`.
uint8_t *NativeProcess::State::shared_alone(uint64_t address, size_t size, int protection) const
{
	size_t count = size;
	auto *const shared = shared_memory(address, count);
	return shared && count == size && covers(address, size, protection) ? shared : nullptr;
}

std::unique_ptr<NativeProcess::State::SharedView> NativeProcess::State::private_view(size_t size, SharedFile &file)
{
	file.descriptor = memfd_create("raven-private-view", MFD_CLOEXEC);
	if (file.descriptor < 0 || ftruncate(file.descriptor, off_t(size)) != 0)
		throw std::runtime_error("cannot create native private memory");
	auto view = std::make_unique<SharedView>();
	view->size = size;
	view->private_pages = true;
	view->host = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file.descriptor, 0);
	if (view->host == MAP_FAILED)
		throw std::runtime_error("cannot map native private memory in host");
	return view;
}

off_t NativeProcess::State::store_part(size_t size)
{
	const off_t length = off_t((size + 4095) & ~size_t(4095));
	if (length > longest_store - store_end)
		throw std::runtime_error("native private memory is used up");
	return std::exchange(store_end, store_end + length);
}

std::unique_ptr<NativeProcess::State::SharedView> NativeProcess::State::store_view(size_t size)
{
	auto view = std::make_unique<SharedView>();
	view->size = (size + 4095) & ~size_t(4095);
	view->private_pages = true;
	view->offset = store_part(size);
	view->host = mmap(nullptr, view->size, PROT_READ | PROT_WRITE, MAP_SHARED, store.descriptor, view->offset);
	if (view->host == MAP_FAILED)
		throw std::runtime_error("cannot map native private memory in host");
	view->store = store.descriptor;
	return view;
}

// The guest maps an image from the file the host maps as well, so what a program keeps in its image, its constant strings above all, is
// read without a call into the kernel. The pages of a lent image are copies of each side's own and stay out.
void NativeProcess::State::share_image(LoadedImage &image)
{
	const auto bytes = image.data();
	const auto share = [&](uint64_t from, uint64_t to) {
		if (from >= to)
			return;
		auto view = std::make_unique<SharedView>();
		view->host = bytes.data() + from;
		view->size = size_t(to - from);
		view->borrowed = true;
		shared_views.insert_or_assign(image.base() + from, std::move(view));
	};
	uint64_t at = 0;
	for (const auto &range : image.lent()) {
		share(at, range.file_offset);
		at = range.file_offset + range.size;
	}
	share(at, bytes.size());
}

void NativeProcess::State::require_stopped() const
{
	if (!child || child->pid() == -1) {
		if (std::getenv("RAVEN_BACKTRACE")) {
			void *frames[32];
			backtrace_symbols_fd(frames, backtrace(frames, 32), 2);
		}
		throw std::runtime_error("native process is not stopped and alive (the guest process is gone)");
	}
	if (!side().stopped && !side().serving && !waiting.task && !requesting) {
		if (std::getenv("RAVEN_BACKTRACE")) {
			void *frames[32];
			backtrace_symbols_fd(frames, backtrace(frames, 32), 2);
		}
		throw std::runtime_error("native process is not stopped and alive (it is running or a resume ended without a stop)");
	}
}

void NativeProcess::State::require_memory() const
{
	if (!child || child->pid() == -1)
		throw std::runtime_error("native guest process is gone");
	if (child->execution_descriptor() < 0)
		require_stopped();
}

bool NativeProcess::State::covers(uint64_t address, size_t size, int protection) const
{
	std::lock_guard memory(memory_lock);
	if (size > UINT64_MAX - address)
		return false;
	const uint64_t end = address + size;
	while (address < end) {
		auto found = mappings.upper_bound(address);
		if (found == mappings.begin())
			return false;
		const auto &mapping = std::prev(found)->second;
		if (address - mapping.address >= mapping.size || (mapping.protection & protection) != protection)
			return false;
		address = std::min(end, mapping.address + mapping.size);
	}
	return true;
}

bool NativeProcess::State::beyond(uint64_t address, size_t size) const
{
	std::lock_guard memory(memory_lock);
	if (!child->linux_side || size > UINT64_MAX - address)
		return false;
	const auto after = mappings.lower_bound(address + size);
	if (after == mappings.begin())
		return true;
	const auto &last = std::prev(after)->second;
	return last.address + last.size <= address;
}

// Empties the x87 and vector registers of an extended state, as Windows starts a thread; the control words and the memory keys stay.
static void clear_vectors(std::vector<uint8_t> &xstate)
{
	constexpr size_t registers = 32, registers_end = 416, present = 512;
	constexpr uint64_t kept = 0x203;
	std::fill(xstate.begin() + registers, xstate.begin() + registers_end, uint8_t(0));
	if (xstate.size() < present + 8)
		return;
	uint64_t parts = 0;
	std::memcpy(&parts, xstate.data() + present, sizeof parts);
	parts &= kept;
	std::memcpy(xstate.data() + present, &parts, sizeof parts);
}

NativeProcess::NativeProcess(std::span<LoadedImage *const> images, const std::string &bootstrap,
	std::chrono::milliseconds setup_timeout, NativeMode mode, uint64_t stack_reserve) : state(std::make_unique<State>())
{
	if (setup_timeout.count() <= 0)
		throw std::runtime_error("native execution requires a positive timeout");
	// Whatever a start put off until its own process is done before the guest exists.
	warm_settle();
	state->mode = mode;
	std::vector<int> descriptors;
	for (auto *mapped_image : images) {
		if (!mapped_image)
			throw std::runtime_error("null native image mapping");
		if (mapped_image->data().size() > state->limit() || mapped_image->base() > state->limit() - mapped_image->data().size())
			throw std::runtime_error("native image does not fit the guest address space");
		descriptors.push_back(mapped_image->descriptor());
		if (mapped_image->lender() >= 0)
			descriptors.push_back(mapped_image->lender());
	}
	// The first thread's stack is as large as the program's headers reserve, as Windows makes it, from 1 MiB to 64 MiB. Both sides map
	// it; the guest is born with its file.
	const uint64_t stack_size = std::clamp<uint64_t>((stack_reserve + 0xffff) & ~uint64_t(0xffff), 1024 * 1024, 64 * 1024 * 1024);
	State::SharedFile stack_file;
	auto stack_view = State::private_view(stack_size, stack_file);
	descriptors.push_back(stack_file.descriptor);
	state->child = std::make_unique<NativeChild>(descriptors, bootstrap, setup_timeout);
	state->child->owner = state->id;
	auto &child = *state->child;
	// Every image is mapped, and each of its sections given its protection, in one stop of the guest.
	std::vector<std::array<uint64_t, 7>> calls;
	std::vector<size_t> image_calls;
	for (auto *mapped_image : images) {
		image_calls.push_back(calls.size());
		calls.push_back({SYS_mmap, mapped_image->base(), mapped_image->data().size(), PROT_NONE, MAP_SHARED | MAP_FIXED_NOREPLACE,
			static_cast<uint64_t>(mapped_image->descriptor()), 0});
		for (const auto &range : mapped_image->lent())
			calls.push_back({SYS_mmap, range.address, range.size, PROT_NONE, MAP_PRIVATE | MAP_FIXED,
				static_cast<uint64_t>(mapped_image->lender()), range.file_offset});
		for (const auto &mapping : mapped_image->mappings())
			calls.push_back({SYS_mprotect, mapping.address, mapping.size, static_cast<uint64_t>(mapping.protection), 0, 0, 0});
	}
	const auto results = child.syscalls(calls);
	for (size_t index = 0; index < images.size(); ++index) {
		if (results[image_calls[index]] != images[index]->base())
			throw std::runtime_error("host does not support exact non-replacing guest mappings");
		for (const auto &mapping : images[index]->mappings()) {
			state->mappings.insert_or_assign(mapping.address, mapping);
			++state->mapping_changes;
		}
		state->share_image(*images[index]);
	}
	state->initial_stack_size = stack_size;
	const uint64_t low_flag = mode == NativeMode::x86 ? MAP_32BIT : 0;
	const auto stack = child.syscall(SYS_mmap, 0, stack_size + 8192, PROT_NONE,
		MAP_PRIVATE | MAP_ANONYMOUS | low_flag, uint64_t(-1));
	if (stack + stack_size + 8192 > state->limit())
		throw std::runtime_error("host placed the native stack outside the guest address space");
	const auto guest_file = static_cast<uint64_t>(stack_file.descriptor);
	if (child.syscall(SYS_mmap, stack + 4096, stack_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, guest_file, 0) != stack + 4096)
		throw std::runtime_error("host placed the native stack's memory elsewhere");
	child.syscall(SYS_close, guest_file);
	state->shared_views.emplace(stack + 4096, std::move(stack_view));
	state->mappings.insert_or_assign(stack + 4096, ImageMapping{stack + 4096, stack_size, 0, PROT_READ | PROT_WRITE});
	++state->mapping_changes;
	state->side().stack_top = stack + 4096 + stack_size;
	state->initial_stack_top = state->side().stack_top;
	if (mode == NativeMode::x86) {
		// 32-bit return addresses cannot name the 64-bit bootstrap gate, so calls return through an INT3 page below 4 GiB.
		const auto page = child.syscall(SYS_mmap, 0, 4096, PROT_READ | PROT_WRITE,
			MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, uint64_t(-1));
		if (page + 4096 > state->limit())
			throw std::runtime_error("host placed the native return gate outside the guest address space");
		state->mappings.insert_or_assign(page, ImageMapping{page, 4096, 0, PROT_READ | PROT_WRITE});
		++state->mapping_changes;
		write_memory(page, std::vector<uint8_t>{0xcc});
		child.syscall(SYS_mprotect, page, 4096, PROT_READ | PROT_EXEC);
		state->mappings.at(page).protection = PROT_READ | PROT_EXEC;
		state->return_gate = page;
	}
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, child.pid(), &registers);
	registers.rax = registers.rbx = registers.rcx = registers.rdx = registers.rsi = registers.rdi = registers.rbp = 0;
	registers.r8 = registers.r9 = registers.r10 = registers.r11 = registers.r12 = registers.r13 = registers.r14 = registers.r15 = 0;
	// Windows code on x86-64 never uses FS; a guest with a C library has its first thread take the library's block as it binds.
	registers.fs_base = 0;
	registers.gs_base = 0;
	registers.orig_rax = uint64_t(-1);
	registers.eflags = 0x202;
	trace(PTRACE_SETREGS, child.pid(), &registers);
	// The threads the runtime starts later are copies of this one.
	auto fresh = context();
	clear_vectors(fresh.xstate);
	set_task_xstate(child.pid(), fresh.xstate);
	if (std::getenv("RAVEN_PARALLEL")) {
		child.enable_parallel();
		// This task only executes owned memory gates, including while every Windows thread is running.
		state->memory_task = child.clone_task(state->side().stack_top);
		state->atomic_gate = map_memory(4096, PROT_READ | PROT_WRITE);
		// The page of gates (gates.S): the locked exchanges, and the routine a stub runs what the runtime asks of the guest with.
		const auto gates = served_stub::gate_page();
		write_memory(state->atomic_gate, gates);
		if (mode == NativeMode::x64 && threaded_host()) {
			static_assert(request_slot * 8 == 2400 && request_routine * 8 == 2560, "the request routine's offsets are written into its code");
			state->request_gate = state->atomic_gate + served_stub::gate_offset(raven_gate_request);
		}
		protect_memory(state->atomic_gate, 4096, PROT_READ | PROT_EXEC);
	}
	// The guest's tasks leave ptrace for the agent: the runtime's own system calls go to its service thread, and what stopped a task for
	// ptrace stops it in the agent's handler. RAVEN_PTRACE keeps them traced, as does the seccomp filter (RAVEN_SECCOMP), which would
	// refuse the agent's calls, and a kernel without Syscall User Dispatch.
	if (agent_runs(mode)) {
		start_agent();
		if (agent_holds_tasks()) {
			hand_to_agent();
			state->agent_holds = true;
		}
	}
	// The filter goes in once the page of gates is there, since a guest waiting in its stub makes the runtime's system calls from it.
	else if (mode == NativeMode::x64 && std::getenv("RAVEN_SECCOMP"))
		install_seccomp();
}

bool NativeProcess::agent_runs(NativeMode mode)
{
	const bool seccomp = mode == NativeMode::x64 && std::getenv("RAVEN_SECCOMP");
	return !seccomp && !std::getenv("RAVEN_PTRACE") && agent_supported();
}

// Host threads that share one waiter for every task (RAVEN_COROUTINE_HOST) keep their tasks traced.
bool NativeProcess::agent_holds_tasks()
{
	return !std::getenv("RAVEN_PARALLEL") || threaded_host();
}

// Whether the kernel has what the agent needs: Syscall User Dispatch (Linux 5.11) and pidfd_open (5.3), asked once.
bool NativeProcess::agent_supported()
{
	static const bool supported = [] {
		if (prctl(PR_SET_SYSCALL_USER_DISPATCH, PR_SYS_DISPATCH_OFF, 0, 0, 0) != 0)
			return false;
		const long descriptor = ::syscall(SYS_pidfd_open, ::getpid(), 0);
		if (descriptor < 0)
			return false;
		close(int(descriptor));
		return true;
	}();
	return supported;
}

NativeProcess::~NativeProcess()
{
	if (std::getenv("RAVEN_PROFILE") && std::getenv("RAVEN_QUEUED_GRAPHICS"))
		std::cerr << "profile: queued calls=" << state->queued_calls << '\n';
	// The thread's view of the call it waits for outlives the process otherwise: a process that ended under a call (ExitProcess from a
	// TLS callback during LoadLibrary) left it naming a task that is gone, and the next process on this thread took it up as its own.
	if (waiting.process == this)
		waiting = {};
	std::erase_if(outer_calls, [this](const OuterCall &outer) { return outer.call.process == this; });
	held_in_stub = false;
	forget_registers();
	// The store goes as a whole.
	for (const auto &[address, view] : state->shared_views)
		view->store = -1;
	if (state->traps_left)
		static_cast<void>(new std::map<uint64_t, ApiTrap>(std::move(state->api_traps)));
}

void NativeProcess::install_seccomp()
{
	auto &child = *state->child;
	// The filter: an x86-64 system call whose instruction pointer is the one after the gate's SYSCALL runs; any other stops the guest
	// for the runtime (SECCOMP_RET_TRACE), which then skips it as it skipped emulated ones.
	// A guest waiting in its stub makes the runtime's calls from the page of gates (raven_gate_request_syscall): that instruction
	// pointer runs as well, or the gate's again when there is no such page. Both lie in pages only the runtime writes.
	const uint64_t after_gate = child.gate + 3;
	const uint64_t after_request = state->request_gate ? state->atomic_gate + served_stub::gate_offset(raven_gate_request_syscall_done) : after_gate;
	const sock_filter program[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 0, 8),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, instruction_pointer)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, uint32_t(after_gate), 0, 2),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, instruction_pointer) + 4),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, uint32_t(after_gate >> 32), 5, 0),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, instruction_pointer)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, uint32_t(after_request), 0, 2),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, instruction_pointer) + 4),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, uint32_t(after_request >> 32), 1, 0),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRACE),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};
	const auto page = child.syscall(SYS_mmap, 0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, uint64_t(-1));
	std::vector<uint8_t> bytes(sizeof program + 16);
	std::memcpy(bytes.data() + 16, program, sizeof program);
	const uint16_t count = sizeof program / sizeof program[0];
	const uint64_t filter = page + 16;
	std::memcpy(bytes.data(), &count, 2);
	std::memcpy(bytes.data() + 8, &filter, 8);
	const iovec local{bytes.data(), bytes.size()};
	const iovec remote{reinterpret_cast<void *>(page), bytes.size()};
	if (process_vm_writev(child.pid(), &local, 1, &remote, 1, 0) != ssize_t(bytes.size()))
		throw std::runtime_error("cannot write the native seccomp filter");
	child.syscall(SYS_prctl, PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	// Every task of the guest takes the filter, the memory task as well, as tasks cloned after it would.
	child.syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, page);
	child.syscall(SYS_munmap, page, 4096);
	// A guest that runs in parallel keeps following its new threads.
	const long clones = state->memory_task > 0 ? PTRACE_O_TRACECLONE : 0;
	trace(PTRACE_SETOPTIONS, child.pid(), reinterpret_cast<void *>(PTRACE_O_EXITKILL | PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACESECCOMP | clones));
	state->seccomp = true;
}

NativeContext NativeProcess::context() const
{
	state->require_stopped();
	NativeContext result{};
	trace(PTRACE_GETREGS, state->child->pid(), &result.registers);
	// The size of the extended state is the processor's, the same for every read: it is learned once, and later reads take a buffer of
	// exactly that size instead of zeroing 64 KiB for each thread switch.
	static size_t xstate_size = 0;
	result.xstate.resize(xstate_size ? xstate_size : 65536);
	iovec buffer{result.xstate.data(), result.xstate.size()};
	if (agent::request(PTRACE_GETREGSET, state->child->pid(), reinterpret_cast<void *>(NT_X86_XSTATE), &buffer) == -1)
		throw std::runtime_error("host cannot expose native XSTATE");
	if (buffer.iov_len < 512 || (xstate_size ? buffer.iov_len != xstate_size : buffer.iov_len >= result.xstate.size()))
		throw std::runtime_error("invalid native XSTATE size");
	xstate_size = buffer.iov_len;
	result.xstate.resize(buffer.iov_len);
	return result;
}

void NativeProcess::set_context(const NativeContext &context)
{
	state->require_stopped();
	// The general registers go first: if the extended state is then refused, they are put back, and nothing has changed.
	// A context saved for a callback carries the general registers alone.
	if (context.xstate.empty()) {
		trace(PTRACE_SETREGS, state->child->pid(), const_cast<user_regs_struct *>(&context.registers));
		state->side().teb = context.registers.gs_base;
		return;
	}
	user_regs_struct previous{};
	trace(PTRACE_GETREGS, state->child->pid(), &previous);
	trace(PTRACE_SETREGS, state->child->pid(), const_cast<user_regs_struct *>(&context.registers));
	iovec buffer{const_cast<uint8_t *>(context.xstate.data()), context.xstate.size()};
	if (agent::request(PTRACE_SETREGSET, state->child->pid(), reinterpret_cast<void *>(NT_X86_XSTATE), &buffer) == -1 || buffer.iov_len != context.xstate.size()) {
		try {
			trace(PTRACE_SETREGS, state->child->pid(), &previous);
		} catch (...) {
			state->child->stop();
		}
		throw std::runtime_error("cannot restore native XSTATE");
	}
	state->side().teb = context.registers.gs_base;
}

std::vector<uint8_t> NativeProcess::read_memory(uint64_t address, size_t size) const
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	if (!state->covers(address, size, PROT_READ)) {
		if (std::vector<uint8_t> result(state->beyond(address, size) ? size : 0);
			!result.empty() && read_side_memory(state->memory_reader(), address, result.data(), size))
			return result;
		throw std::runtime_error("native read exceeds readable guest memory" + (std::getenv("RAVEN_TRACE_API") ? " at " + std::to_string(address) + "+" + std::to_string(size) : std::string()));
	}
	std::vector<uint8_t> result(size);
	for (size_t offset = 0; offset < size;) {
		size_t count = size - offset;
		if (const auto *shared = state->shared_memory(address + offset, count)) {
			std::memcpy(result.data() + offset, shared, count);
			offset += count;
			continue;
		}
		const iovec local{result.data() + offset, count};
		const iovec remote{reinterpret_cast<void *>(address + offset), count};
		// Through the task that lives as long as the process: a host thread beside the turn reads while the turn switches the child.
		CallCycles::instance().copied(address + offset);
		const auto copied = process_vm_readv(state->memory_reader(), &local, 1, &remote, 1, 0);
		if (copied < 0 && errno == EINTR) continue;
		if (copied <= 0)
			throw std::runtime_error("cannot read native guest memory");
		offset += static_cast<size_t>(copied);
	}
	return result;
}

// The task a host thread outside the turn reaches the guest's memory through. The turn points the child at the task of the thread it
// switches to, which may be one that has just ended and whose memory is gone, and it does so while other host threads read that field.
// The memory task lives as long as the process and is set before any host thread runs; the child itself serves where there is none.
pid_t NativeProcess::State::memory_reader() const
{
	return memory_task > 0 ? memory_task : child->pid();
}

uint64_t NativeProcess::kernel_gate() const
{
	return state->agent_task ? state->agent_page + agent::kernel() : 0;
}

// The guest windows by start (see GuestWindow), the kernel gate and what lets go of what a thread held in one: set once, before the
// guest's threads run.
static std::vector<NativeProcess::GuestWindow> guest_windows;
static uint64_t guest_window_gate = 0;
static std::function<void(uint64_t)> leave_guest_window;

static bool read_task(pid_t task, uint64_t address, void *into, size_t size)
{
	const iovec local{into, size};
	const iovec remote{reinterpret_cast<void *>(address), size};
	ssize_t copied;
	do { copied = process_vm_readv(task, &local, 1, &remote, 1, 0); } while (copied < 0 && errno == EINTR);
	return copied == ssize_t(size);
}

void NativeProcess::set_guest_windows(std::vector<GuestWindow> windows, uint64_t gate, std::function<void(uint64_t)> leave)
{
	std::sort(windows.begin(), windows.end(), [](const auto &left, const auto &right) { return left.start < right.start; });
	guest_windows = std::move(windows);
	guest_window_gate = gate;
	leave_guest_window = std::move(leave);
}

// Lets go of what the thread of the block lists as held in its window.
static void leave_listed(pid_t task, uint64_t block)
{
	using Window = NativeProcess::GuestWindow;
	uint32_t count = 0;
	uint64_t held[Window::most];
	if (!read_task(task, block + Window::listed, &count, sizeof count) || count > Window::most || !read_task(task, block + Window::list, held, count * 8))
		throw std::runtime_error("cannot read what a native task holds in a guest window");
	for (uint32_t index = 0; index < count; ++index)
		leave_guest_window(held[index]);
	uint32_t none = 0;
	const iovec local{&none, sizeof none}, remote{reinterpret_cast<void *>(block + Window::listed), sizeof none};
	if (count && process_vm_writev(task, &local, 1, &remote, 1, 0) != ssize_t(sizeof none))
		throw std::runtime_error("cannot clear what a native task holds in a guest window");
}

thread_local char settled_as[400];
const char *settled_told() { return settled_as; }

void NativeProcess::settle_window(pid_t task)
{
	settled_as[0] = 0;
	if (guest_windows.empty())
		return;
	user_regs_struct registers{};
	if (agent::request(PTRACE_GETREGS, task, nullptr, &registers) != 0) {
		snprintf(settled_as, sizeof settled_as, "no registers: %s", strerror(errno));
		return;
	}
	snprintf(settled_as, sizeof settled_as, "rip %llx gate %llx rax %llx orig %llx rsp %llx outside", registers.rip, (unsigned long long)guest_window_gate,
		registers.rax, registers.orig_rax, registers.rsp);
	// In the gate the system call is still to be made at its first instruction, and made at its return.
	uint64_t at = registers.rip;
	const uint64_t gate = guest_window_gate;
	const bool gated = gate && (at == gate || at == gate + 2);
	if (gated && !read_task(task, registers.rsp, &at, 8))
		throw std::runtime_error("cannot read the return address of a native task in the kernel gate");
	const auto after = std::upper_bound(guest_windows.begin(), guest_windows.end(), at,
		[](uint64_t address, const GuestWindow &window) { return address < window.start; });
	if (after == guest_windows.begin())
		return;
	const GuestWindow &window = *(after - 1);
	const uint64_t offset = at - window.start;
	const bool made = gated ? registers.rip == gate + 2 : offset >= window.returned && offset < window.closed;
	const bool several = window.gave != 0;
	const bool unmade = gated ? registers.rip == gate : (offset >= (several ? window.restart : window.opened) && offset <= window.called) ||
		(several ? offset >= window.left && offset < window.gave : offset == window.left);
	snprintf(settled_as, sizeof settled_as, "rip %llx gated %d offset %llx made %d unmade %d several %d opened %x saved %x called %x returned %x closed %x left %x "
		"rax %llx orig %llx r8 %llx", registers.rip, gated, (unsigned long long)offset, made, unmade, several, window.opened, window.saved, window.called,
		window.returned, window.closed, window.left, registers.rax, registers.orig_rax, registers.r8);
	if ((gated && offset != window.returned) || (!made && !unmade))
		return;
	if (gated)
		registers.rsp += 8;
	// A call that sleeps (a wait) and was stopped there is to be restarted by the kernel, two bytes back from where the task goes now:
	// it is made, with EINTR, and the prelude asks the runtime instead.
	if (gated && made && int64_t(registers.orig_rax) >= 0 && int64_t(registers.rax) <= -512 && int64_t(registers.rax) >= -516) {
		registers.orig_rax = uint64_t(-1);
		registers.rax = uint64_t(-EINTR);
	}
	if (!several || (offset >= window.opened && offset < window.noted) || (!gated && (offset == window.letting || offset == window.giving)))
		leave_guest_window(registers.r8);
	if (several)
		leave_listed(task, registers.gs_base);
	if (made || (offset >= window.saved && offset < window.closed)) {
		uint64_t home[2];
		if (!read_task(task, registers.rsp + 16, home, sizeof home))
			throw std::runtime_error("cannot read the home space of a native task in a guest window");
		registers.rdi = home[0];
		registers.rsi = home[1];
	}
	registers.rip = window.start + (made ? window.closed : window.restart);
	if (agent::request(PTRACE_SETREGS, task, nullptr, &registers) != 0)
		throw std::runtime_error("cannot move a native task out of a guest window");
}

int NativeProcess::hand_descriptor(int descriptor)
{
	// The descriptor socket carries one descriptor at a time, which map_file uses under the same lock.
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	if (!state->hand_scratch)
		state->hand_scratch = map_memory(4096, PROT_READ | PROT_WRITE);
	return int(receive_descriptor(descriptor, state->hand_scratch));
}

void NativeProcess::drop_descriptor(int descriptor)
{
	std::lock_guard memory(state->memory_lock);
	memory_syscall(SYS_close, uint64_t(descriptor), 0, 0, 0, 0, 0);
}

bool NativeProcess::memory_beside() const
{
	return state->agent_task && parallel();
}

bool NativeProcess::read_alone(uint64_t address, void *into, size_t size) const
{
	// The records of memory are only tried: whoever holds them may be making the guest's system calls, and the kernel copies meanwhile.
	if (std::unique_lock memory(state->memory_lock, std::try_to_lock); memory)
		if (const auto *shared = state->shared_alone(address, size, PROT_READ)) {
			std::memcpy(into, shared, size);
			return true;
		}
	const pid_t task = state->memory_reader();
	for (size_t offset = 0; offset < size;) {
		const iovec local{static_cast<uint8_t *>(into) + offset, size - offset};
		const iovec remote{reinterpret_cast<void *>(address + offset), size - offset};
		CallCycles::instance().copied(address + offset);
		const auto copied = process_vm_readv(task, &local, 1, &remote, 1, 0);
		if (copied < 0 && errno == EINTR)
			continue;
		if (copied <= 0)
			return false;
		offset += size_t(copied);
	}
	return true;
}

bool NativeProcess::write_alone(uint64_t address, const void *from, size_t size)
{
	if (std::unique_lock memory(state->memory_lock, std::try_to_lock); memory)
		if (auto *shared = state->shared_alone(address, size, PROT_WRITE)) {
			std::memcpy(shared, from, size);
			return true;
		}
	return copy_alone(address, from, size);
}

bool NativeProcess::copy_alone(uint64_t address, const void *from, size_t size)
{
	const pid_t task = state->memory_reader();
	for (size_t offset = 0; offset < size;) {
		const iovec local{const_cast<uint8_t *>(static_cast<const uint8_t *>(from)) + offset, size - offset};
		const iovec remote{reinterpret_cast<void *>(address + offset), size - offset};
		CallCycles::instance().copied(address + offset);
		const auto copied = process_vm_writev(task, &local, 1, &remote, 1, 0);
		if (copied < 0 && errno == EINTR)
			continue;
		if (copied <= 0)
			return false;
		offset += size_t(copied);
	}
	return true;
}

void NativeProcess::write_memory(uint64_t address, std::span<const uint8_t> bytes)
{
	std::lock_guard memory(state->memory_lock);
	state->trap_page.clear();
	validate_write_memory(address,bytes.size());
	if (!bytes.empty() && state->beyond(address, bytes.size())) {
		if (!write_side_memory(state->memory_reader(), address, bytes.data(), bytes.size()))
			throw std::runtime_error("native write exceeds writable guest memory");
		return;
	}
	for (size_t offset = 0; offset < bytes.size();) {
		size_t count = bytes.size() - offset;
		if (auto *shared = state->shared_memory(address + offset, count)) {
			std::memcpy(shared, bytes.data() + offset, count);
			offset += count;
			continue;
		}
		const iovec local{const_cast<uint8_t *>(bytes.data() + offset), count};
		const iovec remote{reinterpret_cast<void *>(address + offset), count};
		CallCycles::instance().copied(address + offset);
		const auto copied = process_vm_writev(state->memory_reader(), &local, 1, &remote, 1, 0);
		if (copied < 0 && errno == EINTR) continue;
		if (copied <= 0)
			throw std::runtime_error("cannot write native guest memory");
		offset += static_cast<size_t>(copied);
	}
}

void NativeProcess::validate_write_memory(uint64_t address,size_t size) const
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	if (!state->covers(address,size,PROT_WRITE) &&
		!(state->beyond(address,size) && side_memory_open(state->memory_reader(),address,size,true))) throw std::runtime_error("native write exceeds writable guest memory");
}

uint64_t NativeProcess::compare_exchange(uint64_t address, uint64_t expected, uint64_t desired, size_t size)
{
	if ((size != 4 && size != 8) || address % size)
		throw std::runtime_error("invalid native atomic memory operand");
	validate_write_memory(address, size);
	if (!parallel()) {
		const auto bytes = read_memory(address, size);
		uint64_t previous = 0;
		std::memcpy(&previous, bytes.data(), size);
		if (previous == (size == 4 ? uint32_t(expected) : expected))
			write_memory(address, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&desired), size));
		return previous;
	}
	// A guest that waits in a stub does the exchange itself.
	if (waiting.task && state->request_gate && !waiting.answered) {
		const uint64_t arguments[] = {address, expected, desired};
		const uint64_t previous = run_in_stub(state->atomic_gate + served_stub::gate_offset(size == 8 ? raven_gate_request_exchange64 : raven_gate_request_exchange32), arguments);
		return size == 4 ? uint32_t(previous) : previous;
	}
	settle_call();
	auto &child = *state->child;
	const pid_t caller = child.pid();
	// A host thread for each guest thread runs the gate in its own stopped task: only the administrative thread traces the other one.
	if (!threaded_host() || !state->side().stopped)
		child.set_pid(state->memory_task);
	user_regs_struct saved{}, registers{};
	try {
		trace(PTRACE_GETREGS, child.pid(), &saved);
		registers = saved;
		registers.rip = state->atomic_gate + served_stub::gate_offset(size == 8 ? raven_gate_exchange64 : raven_gate_exchange32);
		registers.rax = expected;
		registers.rcx = address;
		registers.rdx = desired;
		trace(PTRACE_SETREGS, child.pid(), &registers);
		child.set_timeout(std::chrono::seconds(2));
		trace(PTRACE_CONT, child.pid());
		const int status = child.wait();
		trace(PTRACE_GETREGS, child.pid(), &registers);
		if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP || registers.rip != state->atomic_gate + served_stub::gate_offset(size == 8 ? raven_gate_exchange64_done : raven_gate_exchange32_done) + 1)
			throw std::runtime_error("native atomic operation lost its gate");
		trace(PTRACE_SETREGS, child.pid(), &saved);
	} catch (...) {
		child.stop();
		throw;
	}
	child.set_pid(caller);
	forget_registers();
	return size == 4 ? uint32_t(registers.rax) : registers.rax;
}

uint64_t NativeProcess::memory_syscall(uint64_t number, uint64_t a1, uint64_t a2,
	uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6)
{
	state->require_memory();
	// The agent's service thread shares the guest's memory, descriptors and segments, so it makes every call of the runtime's.
	if (state->agent_task) {
		const uint64_t result = agent_syscall(number, a1, a2, a3, a4, a5, a6);
		++state->agent_calls;
		return result;
	}
	// A guest that waits in its stub makes the call itself, from the page of gates, and goes back to waiting: neither it nor the memory
	// task stops, which a traced call needs four exchanges with the kernel for. Only a filtered guest can: without the filter, a system
	// call of the guest stops it for the runtime wherever it is made.
	if (waiting.task && state->request_gate && !waiting.answered && state->seccomp) {
		const uint64_t arguments[] = {number, a1, a2, a3, a4, a5, a6};
		const uint64_t result = run_in_stub(state->atomic_gate + served_stub::gate_offset(raven_gate_request_syscall), arguments);
		if (result >= uint64_t(-4095))
			throw GuestCallRefused("native", static_cast<int>(-result));
		return result;
	}
	return owned_call(0, 0, number, a1, a2, a3, a4, a5, a6);
}

void NativeProcess::start_agent()
{
	if (state->agent_task)
		throw std::runtime_error("the agent is already started");
	// The agent's system calls are made outside the gate, which the filter stops; under the agent, Syscall User Dispatch takes its place.
	if (state->seccomp)
		throw std::runtime_error("the agent cannot start under the system call filter");
	std::vector<uint8_t> code(agent::code().begin(), agent::code().end());
	spin::fit(code, agent::handler_rounds());
	spin::fit(code, agent::service_rounds());
	if (code.size() > 4096)
		throw std::runtime_error("the agent does not fit its page");
	const uint64_t page = map_memory(4096, PROT_READ | PROT_WRITE);
	write_memory(page, code);
	protect_memory(page, 4096, PROT_READ | PROT_EXEC);
	const int descriptor = memfd_create("raven-agent-service", MFD_CLOEXEC);
	if (descriptor < 0)
		throw std::runtime_error("cannot create the agent's service block");
	uint64_t block = 0;
	try {
		if (ftruncate(descriptor, 4096) != 0)
			throw std::runtime_error("cannot size the agent's service block");
		block = map_descriptor(descriptor, 4096);
	} catch (...) {
		close(descriptor);
		throw;
	}
	close(descriptor);
	const uint64_t stack = map_memory(agent::stack_size, PROT_READ | PROT_WRITE);
	// The service thread takes the segment registers of the task that starts it, and passes them on to the threads it starts.
	user_regs_struct starter{};
	trace(PTRACE_GETREGS, state->child->pid(), &starter);
	state->agent_segments = {starter.fs_base, starter.gs_base, starter.ds, starter.es, starter.fs, starter.gs};
	const uint64_t task = owned_call(page + agent::spawn(), page + agent::spawned(), 0, block, stack + agent::stack_size);
	state->agent_page = page;
	state->agent_service = static_cast<uint64_t *>([&] { std::lock_guard memory(state->memory_lock); return state->shared_views.at(block)->host; }());
	state->agent_task = pid_t(task);
	if (!warm_waiting())
		return;
	state->agent_service[agent::service_block::calm] = 1;
	warm_when_ready([&held = *state] {
		__atomic_store_n(&held.agent_service[agent::service_block::calm], uint64_t(0), __ATOMIC_RELAXED);
		for (const auto &slot : held.agent_slots)
			__atomic_store_n(&slot.room.block[agent::calm], uint64_t(0), __ATOMIC_RELAXED);
	});
}

NativeProcess::AgentRoom NativeProcess::agent_room()
{
	// Rooms come in slabs, one shared mapping each, and a room whose task has ended serves the next one: a block and a stack mapped
	// apart for every thread cost a dozen of the agent's calls and two searches of the address space each, which a program that starts
	// hundreds of threads paid for in whole seconds (in a 32-bit guest above all).
	auto &slots = state->agent_slots;
	size_t slot = slots.size();
	for (size_t at = 0; at < slots.size(); ++at) {
		if (slots[at].task == 0 || (slots[at].task > 0 && !agent::held(slots[at].task))) {
			slot = at;
			break;
		}
	}
	if (slot == slots.size()) {
		constexpr size_t rooms = 32;
		// The blocks first, then the stacks, which lie on boundaries of their size: one stack's worth more leaves room to align them.
		const size_t blocks = rooms * 4096, size = blocks + (rooms + 1) * agent::stack_size;
		const int descriptor = memfd_create("raven-agent-rooms", MFD_CLOEXEC);
		if (descriptor < 0)
			throw std::runtime_error("cannot create the agent's task blocks");
		uint64_t base = 0;
		try {
			if (ftruncate(descriptor, off_t(size)) != 0)
				throw std::runtime_error("cannot size the agent's task blocks");
			base = map_descriptor(descriptor, size);
		} catch (...) {
			close(descriptor);
			throw;
		}
		close(descriptor);
		auto *const host = static_cast<uint8_t *>([&] { std::lock_guard memory(state->memory_lock); return state->shared_views.at(base)->host; }());
		const uint64_t stacks = (base + blocks + agent::stack_size - 1) & ~uint64_t(agent::stack_size - 1);
		for (size_t at = 0; at < rooms; ++at) {
			State::AgentSlot fresh;
			fresh.room.block_guest = base + at * 4096;
			fresh.room.block = reinterpret_cast<uint64_t *>(host + at * 4096);
			fresh.room.stack_guest = stacks + at * agent::stack_size;
			fresh.room.stack = host + (fresh.room.stack_guest - base);
			slots.push_back(fresh);
		}
	}
	slots[slot].task = -1;
	AgentRoom room = slots[slot].room;
	room.slot = slot;
	uint64_t *const block = room.block;
	std::memset(block, 0, 4096);
	block[agent::calm] = warm_waiting();
	// The handler finds the block from its stack pointer: the stack lies on a boundary of its size and names the block first.
	if (room.stack_guest % agent::stack_size)
		throw std::runtime_error("the agent's signal stack is not aligned to its size");
	std::memcpy(room.stack, &room.block_guest, sizeof room.block_guest);
	*reinterpret_cast<volatile uint8_t *>(&block[agent::dispatch_selector]) = SYSCALL_DISPATCH_FILTER_ALLOW;
	// Scratch words of the block for the kernel's structures: a sigaction (four words) and the thread's stack_t (three).
	constexpr size_t action = 500;
	static_assert(action + 4 <= agent::born_stack && (agent::born_stack + 3) * 8 <= 4096, "the kernel's structures must lie in the block");
	// The handlers belong to the process. A task still traced stops for these signals as before, and is resumed without them.
	if (!state->agent_handlers) {
		block[action] = state->agent_page + agent::handler();
		block[action + 1] = SA_SIGINFO | SA_ONSTACK | 0x04000000 /* SA_RESTORER */;
		block[action + 2] = state->agent_page + agent::restorer();
		// Every signal waits while the runtime holds the task: one that comes meanwhile stops it again once it goes on. The one that ends
		// the thread does not wait.
		block[action + 3] = ~(uint64_t(1) << (agent::exit_signal - 1));
		for (const int signal : {SIGSYS, SIGTRAP, SIGSEGV, SIGBUS, SIGILL, SIGFPE, agent::interrupt_signal})
			agent_syscall(SYS_rt_sigaction, uint64_t(signal), room.block_guest + action * 8, 0, 8);
		block[action] = state->agent_page + agent::exit();
		block[action + 1] = SA_ONSTACK | 0x04000000 /* SA_RESTORER */;
		agent_syscall(SYS_rt_sigaction, uint64_t(agent::exit_signal), room.block_guest + action * 8, 0, 8);
		state->agent_handlers = true;
	}
	block[agent::born_stack] = room.stack_guest;
	block[agent::born_stack + 1] = 0;
	block[agent::born_stack + 2] = agent::stack_size;
	block[agent::born_range] = state->agent_page;
	block[agent::born_range + 1] = agent::code().size();
	return room;
}

pid_t NativeProcess::agent_thread(uint64_t stack_top)
{
	if (!state->agent_xstate)
		throw std::runtime_error("threads are started by the agent only once the guest's first task is in its hands");
	const auto room = agent_room();
	const pid_t task = pid_t(agent_syscall(agent::service_block::start_thread, stack_top, room.block_guest));
	state->agent_slots[room.slot].task = task;
	agent::Task born;
	born.task = task;
	// The threads the agent starts join the guest's first process, as a Windows process's threads share one. A device file a driver in
	// the guest opens then keeps one owner: the kernel hands a DRM file over to each new process that uses it and waits out an RCU grace
	// period every time.
	born.group = state->child->process_group();
	born.process = state->child->process_group();
	born.block = room.block;
	born.stack = room.stack;
	born.stack_guest = room.stack_guest;
	born.ring = state->agent_page + agent::ring();
	born.segments = state->agent_segments;
	born.xstate_size = state->agent_xstate;
	agent::hold(born);
	int status = 0;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	pid_t result = 0;
	while ((result = agent::wait(task, &status, WNOHANG)) == 0 && std::chrono::steady_clock::now() < deadline)
		sched_yield();
	user_regs_struct registers{};
	if (result == task && WIFSTOPPED(status) && WSTOPSIG(status) == SIGTRAP)
		agent::request(PTRACE_GETREGS, task, nullptr, &registers);
	if (registers.rip != state->agent_page + agent::born() + 1 || room.block[agent::born_results] || room.block[agent::born_results + 1]) {
		const auto stack_result = int64_t(room.block[agent::born_results]), dispatch_result = int64_t(room.block[agent::born_results + 1]);
		agent::end(task);
		while (agent::wait(task, &status, 0) == -1 && errno == EINTR) {}
		throw std::runtime_error("a thread started by the agent did not reach it (alternate stack " + std::to_string(stack_result) +
			", dispatch " + std::to_string(dispatch_result) + ")");
	}
	forget_registers();
	return task;
}

void NativeProcess::hand_to_agent()
{
	// Tasks a single thread reaps for every host thread report their ends there, which the agent does not watch.
	if (parallel() && !threaded_host())
		throw std::runtime_error("only a guest whose host threads wait for their own tasks can be handed to the agent");
	state->require_stopped();
	if (!state->agent_task)
		throw std::runtime_error("the agent is not started");
	auto &child = *state->child;
	const pid_t task = child.pid();
	if (agent::held(task))
		throw std::runtime_error("the task is already held by the agent");
	// No tracer ends a task in the agent's hands with the runtime (PTRACE_O_EXITKILL): the guest's warden does, before any task leaves.
	if (!state->agent_warden)
		state->agent_warden = pid_t(agent_syscall(agent::service_block::start_warden, uint64_t(::getpid())));
	const auto room = agent_room();
	const uint64_t block_guest = room.block_guest;
	// The alternate stack and the dispatch belong to the thread: the task sets them up itself, through the gate.
	owned_call(0, 0, SYS_sigaltstack, block_guest + agent::born_stack * 8, 0);
	owned_call(0, 0, SYS_prctl, PR_SET_SYSCALL_USER_DISPATCH, PR_SYS_DISPATCH_ON, state->agent_page, agent::code().size(),
		block_guest + agent::dispatch_selector * 8);
	// The extended state keeps the size ptrace gives it, which a signal frame may not have.
	std::vector<uint8_t> probe(65536);
	iovec extended{probe.data(), probe.size()};
	if (agent::request(PTRACE_GETREGSET, task, reinterpret_cast<void *>(NT_X86_XSTATE), &extended) == -1)
		throw std::runtime_error("host cannot expose native XSTATE");
	// The task goes to the agent's breakpoint untraced, and is held in the handler where it stood stopped.
	user_regs_struct held{};
	trace(PTRACE_GETREGS, task, &held);
	user_regs_struct park = held;
	park.rip = state->agent_page + agent::park();
	park.cs = 0x33;
	park.ss = 0x2b;
	trace(PTRACE_SETREGS, task, &park);
	trace(PTRACE_DETACH, task);
	agent::Task handed;
	handed.task = task;
	handed.group = child.process_group();
	handed.process = child.process_group();
	handed.block = room.block;
	handed.stack = room.stack;
	handed.stack_guest = room.stack_guest;
	handed.ring = state->agent_page + agent::ring();
	handed.segments = {held.fs_base, held.gs_base, held.ds, held.es, held.fs, held.gs};
	handed.xstate_size = extended.iov_len;
	state->agent_xstate = extended.iov_len;
	agent::hold(handed);
	state->agent_slots[room.slot].task = task;
	int status = 0;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	pid_t result = 0;
	while ((result = agent::wait(task, &status, WNOHANG)) == 0 && std::chrono::steady_clock::now() < deadline)
		sched_yield();
	user_regs_struct parked{};
	if (result == task && WIFSTOPPED(status) && WSTOPSIG(status) == SIGTRAP)
		trace(PTRACE_GETREGS, task, &parked);
	if (parked.rip != state->agent_page + agent::park() + 1) {
		child.stop();
		throw std::runtime_error("the task did not reach the agent");
	}
	trace(PTRACE_SETREGS, task, &held);
}

uint64_t NativeProcess::linux_side() const
{
	return state->child->linux_side;
}

uint64_t NativeProcess::dispatch_selector(pid_t task) const
{
	for (const auto &slot : state->agent_slots)
		if (task > 0 && slot.task == task)
			return slot.room.block_guest + agent::dispatch_selector * 8;
	return 0;
}

bool NativeProcess::bind_linux_thread(uint64_t teb, pid_t task)
{
	// One guest thread at a time runs on the guest's first task.
	const uint64_t selector = linux_side() && teb ? dispatch_selector(task > 0 ? task : state->child->pid()) : 0;
	if (selector)
		write_memory(teb + RAVEN_TEB_LINUX_SELECTOR, std::span(reinterpret_cast<const uint8_t *>(&selector), sizeof selector));
	return selector != 0;
}

void NativeProcess::bind_waiting_thread(uint64_t teb, pid_t task)
{
	// A thread on a task of its own, which the agent holds, sleeps on the kernel's futex itself; threads that take turns on one task must
	// leave their waits to the runtime, since a sleep there would stop them all (see raven-rtl/address.c).
	const uint64_t selector = state->mode == NativeMode::x64 && state->agent_holds && parallel() && teb ?
		dispatch_selector(task > 0 ? task : state->child->pid()) : 0;
	if (selector)
		write_memory(teb + RAVEN_TEB_WAIT_SELECTOR, std::span(reinterpret_cast<const uint8_t *>(&selector), sizeof selector));
}

pid_t NativeProcess::agent_task() const
{
	return state->agent_task;
}

uint64_t NativeProcess::agent_calls() const
{
	return state->agent_calls;
}

NativeProcess::AgentHold NativeProcess::hold_agent()
{
	// On one processor the thread would only keep the runtime from running, and a start prepared ahead of its request is in no hurry.
	static const bool alone = std::thread::hardware_concurrency() < 2;
	if (!state->agent_task || alone || warm_waiting())
		return AgentHold();
	auto *const count = reinterpret_cast<uint32_t *>(&state->agent_service[agent::service_block::held]);
	if (!__atomic_fetch_add(count, 1, __ATOMIC_ACQ_REL))
		::syscall(SYS_futex, &state->agent_service[agent::service_block::state], FUTEX_WAKE, 1, nullptr, nullptr, 0);
	return AgentHold(count);
}

uint64_t NativeProcess::agent_syscall(uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6)
{
	namespace word = agent::service_block;
	if (!state->agent_task)
		throw std::runtime_error("the agent is not started");
	std::lock_guard lock(state->agent_lock);
	uint64_t *const service = state->agent_service;
	auto *const progress = reinterpret_cast<uint32_t *>(&service[word::state]);
	service[word::number] = number;
	const uint64_t arguments[] = {a1, a2, a3, a4, a5, a6};
	std::memcpy(&service[word::arguments], arguments, sizeof arguments);
	__atomic_store_n(progress, word::waiting, __ATOMIC_RELEASE);
	::syscall(SYS_futex, progress, FUTEX_WAKE, 1, nullptr, nullptr, 0);
	// Most calls take a few microseconds, less than going to sleep for them does. A start prepared ahead of its request is in no hurry. An
	// operation of several calls waits for the slower ones as well: a sleep takes ten times as long as they do.
	static const bool alone = std::thread::hardware_concurrency() < 2;
	const unsigned most = __atomic_load_n(reinterpret_cast<const uint32_t *>(&service[word::held]), __ATOMIC_RELAXED) ? 1000 : 400;
	for (unsigned looks = alone || warm_waiting() ? 0 : spin::rounds(most); looks && __atomic_load_n(progress, __ATOMIC_ACQUIRE) != word::done; --looks)
		__builtin_ia32_pause();
	const timespec slice{0, 100'000'000};
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (__atomic_load_n(progress, __ATOMIC_ACQUIRE) != word::done) {
		if (std::chrono::steady_clock::now() >= deadline)
			throw std::runtime_error("the agent's service thread did not answer");
		::syscall(SYS_futex, progress, FUTEX_WAIT, word::waiting, &slice, nullptr, 0);
	}
	const uint64_t result = service[word::result];
	__atomic_store_n(progress, word::idle, __ATOMIC_RELAXED);
	if (result >= uint64_t(-4095))
		throw GuestCallRefused("agent", static_cast<int>(-result));
	return result;
}

uint64_t NativeProcess::owned_call(uint64_t entry, uint64_t trap, uint64_t number, uint64_t a1, uint64_t a2,
	uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6)
{
	settle_call();
	// A Linux system call leaves the extended processor state alone, so only the general registers the gate uses are kept.
	auto &child = *state->child;
	if (!entry) {
		entry = child.gate + 1;
		trap = child.gate + 3;
	}
	struct SelectedTask {
		NativeChild &child;
		pid_t previous;
		~SelectedTask()
		{
			if (child.pid() != -1)
				child.set_pid(previous);
			forget_registers();
		}
	} selected{child, child.pid()};
	if (!state->side().stopped) {
		if (state->memory_task <= 0)
			throw std::runtime_error("native process has no memory task");
		child.set_pid(state->memory_task);
	}
	user_regs_struct saved{};
	trace(PTRACE_GETREGS, child.pid(), &saved);
	child.set_timeout(std::chrono::seconds(2));
	uint64_t result = 0;
	try {
		result = child.run_owned(entry, trap, number, a1, a2, a3, a4, a5, a6);
	} catch (...) {
		try {
			user_regs_struct where{};
			if (child.pid() != -1)
				trace(PTRACE_GETREGS, child.pid(), &where);
			if (child.pid() == -1 || where.rip != trap + 1)
				throw std::runtime_error("native memory operation lost its gate");
			trace(PTRACE_SETREGS, child.pid(), &saved);
		} catch (...) {
			child.stop();
			throw;
		}
		throw;
	}
	try {
		trace(PTRACE_SETREGS, child.pid(), &saved);
	} catch (...) {
		child.stop();
		throw;
	}
	return result;
}

static void memory_range(uint64_t address, size_t size, int protection, uint64_t limit)
{
	if (!size || size % 4096 || size > (uint64_t(1) << 42) || address % 4096 ||
		address >= limit || size > limit - address || (protection & ~(PROT_READ | PROT_WRITE | PROT_EXEC)))
		throw std::runtime_error("invalid native memory range or protection");
}

// MAP_32BIT only reaches the 1 GiB window that also holds the images, so 32-bit allocations take the lowest free 64 KiB aligned gap
// of the child's own address space and are then mapped there without replacing anything.
static uint64_t low_gap(pid_t pid, uint64_t size, uint64_t limit)
{
	std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
	constexpr uint64_t granularity = 0x10000;
	uint64_t candidate = granularity;
	std::string line;
	while (std::getline(maps, line)) {
		const auto dash = line.find('-');
		const uint64_t start = std::stoull(line.substr(0, dash), nullptr, 16);
		const uint64_t end = std::stoull(line.substr(dash + 1), nullptr, 16);
		if (start >= limit)
			break;
		if (start >= candidate && start - candidate >= size)
			return candidate;
		candidate = std::max(candidate, (end + granularity - 1) & ~(granularity - 1));
	}
	return candidate < limit && limit - candidate >= size ? candidate : 0;
}

// Where the next allocation of a 32-bit program goes; one that no gap is left for is refused before anything is mapped, since the
// system's own choice would lie above 4 GiB.
static uint64_t low_place(pid_t pid, uint64_t size, uint64_t limit)
{
	const auto place = low_gap(pid, size, limit);
	if (!place)
		throw std::bad_alloc();
	return place;
}

uint64_t NativeProcess::map_memory(size_t size, int protection, uint64_t address)
{
	return map_pages(size, protection, address, std::nullopt);
}

uint64_t NativeProcess::map_pages(size_t size, int protection, uint64_t address, std::optional<uint64_t> stored)
{
	std::lock_guard memory(state->memory_lock);
	state->trap_page.clear();
	state->require_memory();
	memory_range(address, size, protection, state->limit());
	state->allocations.reserve(state->allocations.size() + 1);
	const auto hint = address ? address : state->mode == NativeMode::x86 ? low_place(state->memory_reader(), size, state->limit()) : 0;
	const auto mapped = memory_syscall(SYS_mmap, hint, size, static_cast<uint64_t>(protection),
		(stored ? MAP_SHARED : MAP_PRIVATE | MAP_ANONYMOUS | (protection == PROT_NONE ? MAP_NORESERVE : 0)) | (hint ? MAP_FIXED_NOREPLACE : 0),
		stored ? state->guest_store : uint64_t(-1), stored.value_or(0));
	if ((address && mapped != address) || mapped >= state->limit() || size > state->limit() - mapped) {
		state->child->stop();
		throw std::runtime_error("host returned an invalid native allocation address");
	}
	state->mappings.insert_or_assign(mapped, ImageMapping{mapped, size, 0, protection});
	++state->mapping_changes;
	state->allocations.emplace_back(mapped, size);
	return mapped;
}

NativeProcess::StoredPages NativeProcess::store_pages(size_t size)
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	open_store();
	return {state->store.descriptor, uint64_t(state->store_part(size))};
}

uint64_t NativeProcess::map_stored(uint64_t offset, size_t size)
{
	std::lock_guard memory(state->memory_lock);
	state->trap_page.clear();
	state->require_memory();
	memory_range(0, size, PROT_READ | PROT_WRITE, state->limit());
	return map_view(state->guest_store, size, offset, 0);
}

uint64_t NativeProcess::map_shared(int descriptor, size_t size, uint64_t offset, uint64_t address)
{
	return map_file(descriptor, size, offset, false, address);
}

uint64_t NativeProcess::map_descriptor(int descriptor, size_t size, uint64_t offset, bool optional)
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	memory_range(0, size, PROT_READ | PROT_WRITE, state->limit());
	const auto flags = fcntl(descriptor, F_GETFL);
	if (flags == -1 || (flags & O_ACCMODE) != O_RDWR || (offset & 4095) || offset > INT64_MAX || size > INT64_MAX - offset)
		throw std::runtime_error("invalid native mapping descriptor or offset");
	// map_file takes a scratch page first, which can take the first granule of the gap the view would go in.
	if (optional && state->mode == NativeMode::x86 && !low_gap(state->memory_reader(), size + 0x10000, state->limit()))
		return 0;
	auto view = std::make_unique<State::SharedView>();
	view->size = size;
	view->host = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, descriptor, off_t(offset));
	if (view->host == MAP_FAILED)
		throw std::runtime_error("cannot map native descriptor in host");
	const auto address = map_file(descriptor, size, offset, true);
	try { state->shared_views.emplace(address, std::move(view)); }
	catch (...) { unmap_memory(address); throw; }
	return address;
}

uint64_t NativeProcess::receive_descriptor(int descriptor, uint64_t scratch)
{
	// The trusted syscall gate uses the Linux x64 ABI for both PE architectures.
	iovec vector{reinterpret_cast<void *>(scratch + 80), 1};
	msghdr message{};
	message.msg_iov = reinterpret_cast<iovec *>(scratch + 64);
	message.msg_iovlen = 1;
	message.msg_control = reinterpret_cast<void *>(scratch + 96);
	message.msg_controllen = CMSG_SPACE(sizeof(int));
	std::array<uint8_t, 128> bytes{};
	static_assert(sizeof message <= 64 && sizeof vector <= 16 && CMSG_SPACE(sizeof(int)) <= 32);
	std::memcpy(bytes.data(), &message, sizeof message);
	std::memcpy(bytes.data() + 64, &vector, sizeof vector);
	write_memory(scratch, bytes);
	state->child->send_descriptor(descriptor);
	struct Transfer {
		NativeChild &child;
		bool received = false;
		~Transfer() { if (!received) child.stop(); }
	} transfer{*state->child};
	uint64_t result;
	do { result = memory_syscall(SYS_recvmsg, state->child->descriptor_socket(), scratch, MSG_CMSG_CLOEXEC | MSG_DONTWAIT); }
	while (result == uint64_t(-EINTR));
	const auto answer = read_memory(scratch, bytes.size());
	std::memcpy(&message, answer.data(), sizeof message);
	cmsghdr header{};
	std::memcpy(&header, answer.data() + 96, sizeof header);
	int received = -1;
	std::memcpy(&received, answer.data() + 96 + CMSG_LEN(0), sizeof received);
	if (result != 1 || (message.msg_flags & (MSG_CTRUNC | MSG_TRUNC)) || message.msg_controllen != CMSG_SPACE(sizeof(int)) ||
		header.cmsg_level != SOL_SOCKET || header.cmsg_type != SCM_RIGHTS || header.cmsg_len != CMSG_LEN(sizeof(int)) || received < 0) {
		throw std::runtime_error("invalid native mapping descriptor transfer");
	}
	transfer.received = true;
	return uint64_t(received);
}

// Windows places views on the 64 KiB allocation granularity and programs round view addresses down to it, so a view starts on such a
// boundary, which the kernel does not choose by itself: 64-bit programs get their views one after another from a place where nothing else
// is put, and a view that finds something there all the same goes further on.
uint64_t NativeProcess::map_view(uint64_t guest_descriptor, size_t size, uint64_t offset, uint64_t address)
{
	constexpr uint64_t granularity = 0x10000, further = uint64_t(1) << 36, last = 0x600000000000;
	state->allocations.reserve(state->allocations.size() + 1);
	const bool chosen = !address && state->mode != NativeMode::x86;
	if (!address && !chosen)
		address = low_place(state->memory_reader(), size, state->limit());
	uint64_t mapped = 0;
	for (unsigned tries = 0; !mapped; ++tries) {
		if (state->next_view + size > last)
			state->next_view = State::first_view;
		const uint64_t place = chosen ? state->next_view : address;
		try {
			mapped = memory_syscall(SYS_mmap, place, size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED_NOREPLACE, guest_descriptor, offset);
		} catch (const GuestCallRefused &refusal) {
			if (!chosen || refusal.error != EEXIST || tries == 8)
				throw;
			state->next_view += further;
			continue;
		}
		if (mapped != place) {
			state->child->stop();
			throw std::runtime_error("host returned an invalid shared mapping address");
		}
		if (chosen)
			state->next_view += (size + 2 * granularity - 1) & ~(granularity - 1);
	}
	state->mappings.insert_or_assign(mapped, ImageMapping{mapped, size, 0, PROT_READ | PROT_WRITE});
	++state->mapping_changes;
	state->allocations.emplace_back(mapped, size);
	return mapped;
}

uint64_t NativeProcess::map_file(int descriptor, size_t size, uint64_t offset, bool transfer, uint64_t address)
{
	std::lock_guard memory(state->memory_lock);
	state->trap_page.clear();
	state->require_memory();
	memory_range(0, size, PROT_READ | PROT_WRITE, state->limit());
	state->allocations.reserve(state->allocations.size() + 1);
	const auto awake = hold_agent();
	const auto path = "/proc/" + std::to_string(getpid()) + "/fd/" + std::to_string(descriptor);
	std::vector<uint8_t> name(path.begin(), path.end());
	name.push_back(0);
	const auto scratch = map_memory(4096, PROT_READ | PROT_WRITE);
	uint64_t guest_descriptor = uint64_t(-1), mapped = 0;
	try {
		if (transfer) {
			guest_descriptor = receive_descriptor(descriptor, scratch);
		} else {
			write_memory(scratch, name);
			// Reopen only the host-owned memfd; guest code never executes the Linux syscall.
			guest_descriptor = memory_syscall(SYS_openat, uint64_t(AT_FDCWD), scratch, O_RDWR | O_CLOEXEC);
		}
		mapped = map_view(guest_descriptor, size, offset, address);
		memory_syscall(SYS_close, guest_descriptor, 0);
		guest_descriptor = uint64_t(-1);
		unmap_memory(scratch);
		return mapped;
	} catch (...) {
		try {
			if (mapped)
				unmap_memory(mapped);
			if (guest_descriptor != uint64_t(-1))
				memory_syscall(SYS_close, guest_descriptor, 0);
			unmap_memory(scratch);
		} catch (...) {
			state->child->stop();
		}
		throw;
	}
}

uint64_t NativeProcess::mapping_changes() const
{
	std::lock_guard memory(state->memory_lock);
	return state->mapping_changes;
}

bool NativeProcess::has_protection(uint64_t address, size_t size, int protection) const
{
	std::lock_guard memory(state->memory_lock);
	const uint64_t end = address + size;
	while (address < end) {
		const auto after = state->mappings.upper_bound(address);
		if (after == state->mappings.begin())
			return false;
		const auto &mapping = std::prev(after)->second;
		if (address - mapping.address >= mapping.size || mapping.protection != protection)
			return false;
		address = mapping.address + mapping.size;
	}
	return true;
}

void NativeProcess::protect_memory(uint64_t address, size_t size, int protection)
{
	std::lock_guard memory(state->memory_lock);
	state->trap_page.clear();
	protect_range(address, size, protection, false);
}

void NativeProcess::protect_image(uint64_t address, size_t size, int protection)
{
	protect_range(address, size, protection, true);
}

void NativeProcess::protect_range(uint64_t address, size_t size, int protection, bool image)
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	memory_range(address, size, protection, state->limit());
	const auto owned = std::find_if(state->allocations.begin(), state->allocations.end(), [&](const auto &allocation) {
		return address >= allocation.first && address - allocation.first < allocation.second &&
			size <= allocation.second - (address - allocation.first);
	});
	if (owned == state->allocations.end() && image) {
		// A program may also protect the pages of an image it was loaded from: they are accepted when mappings cover the whole range.
		uint64_t cursor = address;
		while (cursor < address + size) {
			const auto after = state->mappings.upper_bound(cursor);
			if (after == state->mappings.begin() || cursor - std::prev(after)->second.address >= std::prev(after)->second.size)
				throw std::runtime_error("native protection range is outside a dynamic allocation");
			cursor = std::prev(after)->second.address + std::prev(after)->second.size;
		}
	} else if (owned == state->allocations.end()) {
		throw std::runtime_error("native protection range is outside a dynamic allocation");
	}
	// Only the mappings the range touches are split; they are replaced once the guest's protection has changed.
	const uint64_t end = address + size;
	auto first_touched = state->mappings.upper_bound(address);
	if (first_touched != state->mappings.begin() && std::prev(first_touched)->second.address + std::prev(first_touched)->second.size > address)
		--first_touched;
	auto past_touched = first_touched;
	std::vector<ImageMapping> pieces;
	for (; past_touched != state->mappings.end() && past_touched->second.address < end; ++past_touched) {
		const auto &mapping = past_touched->second;
		const uint64_t last = mapping.address + mapping.size;
		if (mapping.address < address)
			pieces.push_back({mapping.address, address - mapping.address, 0, mapping.protection});
		const uint64_t first = std::max(mapping.address, address);
		pieces.push_back({first, std::min(last, end) - first, 0, protection});
		if (last > end)
			pieces.push_back({end, last - end, 0, mapping.protection});
	}
	memory_syscall(SYS_mprotect, address, size, static_cast<uint64_t>(protection));
	state->mappings.erase(first_touched, past_touched);
	++state->mapping_changes;
	for (const auto &piece : pieces)
		state->mappings.insert_or_assign(piece.address, piece);
}

void NativeProcess::unmap_memory(uint64_t address)
{
	std::lock_guard memory(state->memory_lock);
	state->trap_page.clear();
	state->require_memory();
	const auto owned = std::find_if(state->allocations.begin(), state->allocations.end(), [&](const auto &allocation) {
		return allocation.first == address;
	});
	if (owned == state->allocations.end())
		throw std::runtime_error("native release requires a dynamic allocation base");
	const uint64_t end = address + owned->second;
	memory_syscall(SYS_munmap, address, owned->second);
	std::erase_if(state->queued_blocks, [address](const auto &entry) { return entry.first == address; });
	if (const auto view = state->shared_views.find(address); view != state->shared_views.end())
		state->served_owners.erase(static_cast<uint64_t *>(view->second->host));
	state->shared_views.erase(address);
	state->mappings.erase(state->mappings.lower_bound(address), state->mappings.lower_bound(end));
	++state->mapping_changes;
	state->api_traps.erase(state->api_traps.lower_bound(address), state->api_traps.lower_bound(end));
	state->last_trap = state->api_traps.end();
	state->allocations.erase(owned);
}

uint64_t NativeProcess::lend_memory(size_t size)
{
	{
		std::lock_guard memory(state->memory_lock);
		const auto free = std::find_if(state->unlent.rbegin(), state->unlent.rend(), [size](const auto &block) { return block.second == size; });
		if (free != state->unlent.rend()) {
			const uint64_t address = free->first;
			state->unlent.erase(std::next(free).base());
			return address;
		}
	}
	// The runtime reads and writes these pages through a view of its own.
	const int descriptor = memfd_create("raven-lent", MFD_CLOEXEC);
	const struct Close { int descriptor; ~Close() { ::close(descriptor); } } close_after{descriptor};
	if (descriptor < 0 || ftruncate(descriptor, off_t(size)) != 0)
		return map_memory(size, PROT_READ | PROT_WRITE);
	return map_descriptor(descriptor, size);
}

void NativeProcess::return_memory(uint64_t address)
{
	{
		std::lock_guard memory(state->memory_lock);
		const auto owned = std::find_if(state->allocations.begin(), state->allocations.end(), [&](const auto &allocation) {
			return allocation.first == address;
		});
		if (owned != state->allocations.end() && state->unlent.size() < 16) {
			state->unlent.push_back(*owned);
			return;
		}
	}
	unmap_memory(address);
}

bool NativeProcess::memory_available(uint64_t address, size_t size) const
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	memory_range(address,size,PROT_NONE,state->limit());
	const auto end = address+size;
	const auto stack = state->initial_stack_top-state->initial_stack_size-4096;
	if (address < state->initial_stack_top+4096 && stack < end)
		return false;
	// Mappings do not overlap, so only the one starting at or before the range and the first one after its start can meet it.
	auto after = state->mappings.upper_bound(address);
	if (after != state->mappings.end() && after->second.address < end)
		return false;
	if (after != state->mappings.begin() && address < std::prev(after)->second.address+std::prev(after)->second.size)
		return false;
	// The host maps a few things of its own into the guest near the top of the address space (the loader, vdso, its stack); the
	// runtime does not track those, so a range up there is checked against the guest's own map.
	if (end > 0x700000000000ULL) {
		std::ifstream maps("/proc/" + std::to_string(state->memory_reader()) + "/maps");
		std::string line;
		while (std::getline(maps, line)) {
			uint64_t first = 0, last = 0;
			if (std::sscanf(line.c_str(), "%" SCNx64 "-%" SCNx64, &first, &last) == 2 && address < last && first < end)
				return false;
		}
	}
	return true;
}

void NativeProcess::discard_memory(uint64_t address, size_t size)
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	memory_range(address,size,PROT_NONE,state->limit());
	const auto owned = std::find_if(state->allocations.begin(),state->allocations.end(),[&](const auto &allocation) {
		return address >= allocation.first && address-allocation.first < allocation.second &&
			size <= allocation.second-(address-allocation.first);
	});
	if (owned == state->allocations.end())
		throw std::runtime_error("native discard range is outside a dynamic allocation");
	const auto view = state->shared_views.find(owned->first);
	if (view == state->shared_views.end() || !view->second->private_pages) {
		memory_syscall(SYS_madvise,address,size,MADV_DONTNEED);
		return;
	}
	// MADV_DONTNEED leaves shared pages as they are. The host's view is always writable, as MADV_REMOVE needs, whatever the guest's is.
	if (madvise(static_cast<uint8_t *>(view->second->host) + (address - owned->first), size, MADV_REMOVE) != 0)
		throw std::runtime_error("cannot discard native shared memory");
}

void NativeProcess::open_store()
{
	if (state->store.descriptor >= 0)
		return;
	State::SharedFile made;
	made.descriptor = memfd_create("raven-private-store", MFD_CLOEXEC);
	if (made.descriptor < 0 || ftruncate(made.descriptor, State::longest_store) != 0)
		throw std::runtime_error("cannot create native private memory");
	const auto scratch = map_memory(4096, PROT_READ | PROT_WRITE);
	state->guest_store = receive_descriptor(made.descriptor, scratch);
	unmap_memory(scratch);
	std::swap(state->store.descriptor, made.descriptor);
}

void NativeProcess::share_memory(uint64_t address, size_t size)
{
	std::lock_guard memory(state->memory_lock);
	state->trap_page.clear();
	state->require_memory();
	memory_range(address, size, PROT_NONE, state->limit());
	const auto owned = std::find(state->allocations.begin(), state->allocations.end(), std::pair<uint64_t, uint64_t>(address, size));
	if (owned == state->allocations.end() || state->shared_views.contains(address) || !has_protection(address, size, PROT_NONE))
		throw std::runtime_error("native shared memory requires an untouched reservation");
	open_store();
	auto view = state->store_view(size);
	if (memory_syscall(SYS_mmap, address, size, PROT_NONE, MAP_SHARED | MAP_FIXED, state->guest_store, uint64_t(view->offset)) != address) {
		state->child->stop();
		throw std::runtime_error("host returned an invalid shared memory address");
	}
	state->shared_views.emplace(address, std::move(view));
}

uint64_t NativeProcess::map_shared_memory(size_t size, int protection)
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	memory_range(0, size, protection, state->limit());
	if (protection == (PROT_READ | PROT_WRITE)) {
		const auto spare = std::find_if(state->spare_views.begin(), state->spare_views.end(), [size](const auto &block) { return block.second == size; });
		if (spare != state->spare_views.end()) {
			const uint64_t address = spare->first;
			state->spare_views.erase(spare);
			return address;
		}
	}
	open_store();
	auto view = state->store_view(size);
	const auto address = map_pages(size, protection, 0, uint64_t(view->offset));
	try {
		state->shared_views.emplace(address, std::move(view));
	} catch (...) {
		unmap_memory(address);
		throw;
	}
	return address;
}

void NativeProcess::return_shared_memory(uint64_t address)
{
	std::lock_guard memory(state->memory_lock);
	const auto view = state->shared_views.find(address);
	if (view == state->shared_views.end() || state->spare_views.size() >= 16 || !has_protection(address, view->second->size, PROT_READ | PROT_WRITE)) {
		unmap_memory(address);
		return;
	}
	std::erase_if(state->queued_blocks, [address](const auto &entry) { return entry.first == address; });
	state->served_owners.erase(static_cast<uint64_t *>(view->second->host));
	std::memset(view->second->host, 0, view->second->size);
	state->spare_views.emplace_back(address, view->second->size);
}

void NativeProcess::map_image(LoadedImage &image)
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	const auto base = image.base();
	const auto size = image.data().size();
	memory_range(base, size, PROT_NONE, state->limit());
	const auto mappings = image.mappings();
	state->image_allocations.reserve(state->image_allocations.size() + 1);
	const auto awake = hold_agent();
	const auto path = "/proc/" + std::to_string(getpid()) + "/fd/" + std::to_string(image.descriptor());
	std::vector<uint8_t> name(path.begin(), path.end());
	name.push_back(0);
	uint64_t scratch = 0;
	uint64_t descriptor = uint64_t(-1);
	bool mapped = false;
	try {
		scratch = map_memory(4096, PROT_READ | PROT_WRITE);
		write_memory(scratch, name);
		// Reopen only the host-owned memfd; guest code never executes the Linux syscall.
		descriptor = memory_syscall(SYS_openat, uint64_t(AT_FDCWD), scratch, O_RDWR | O_CLOEXEC);
		const auto result = memory_syscall(SYS_mmap, base, size, PROT_NONE,
			MAP_SHARED | MAP_FIXED_NOREPLACE, descriptor);
		if (result != base) {
			state->child->stop();
			throw std::runtime_error("host returned an invalid native image address");
		}
		mapped = true;
		for (const auto &mapping : mappings)
			memory_syscall(SYS_mprotect, mapping.address, mapping.size, static_cast<uint64_t>(mapping.protection));
		memory_syscall(SYS_close, descriptor, 0);
		descriptor = uint64_t(-1);
		unmap_memory(scratch);
		scratch = 0;
		for (const auto &mapping : mappings)
			state->mappings.insert_or_assign(mapping.address, mapping);
			++state->mapping_changes;
		state->image_allocations.emplace_back(base, size);
		state->share_image(image);
	} catch (...) {
		try {
			if (mapped)
				memory_syscall(SYS_munmap, base, size);
			if (descriptor != uint64_t(-1))
				memory_syscall(SYS_close, descriptor, 0);
			if (scratch)
				unmap_memory(scratch);
		} catch (...) {
			state->child->stop();
		}
		throw;
	}
}

void NativeProcess::unmap_image(uint64_t address)
{
	std::lock_guard memory(state->memory_lock);
	state->require_memory();
	const auto owned = std::find_if(state->image_allocations.begin(), state->image_allocations.end(), [&](const auto &image) {
		return image.first == address;
	});
	if (owned == state->image_allocations.end())
		throw std::runtime_error("native image release requires a dynamically mapped image base");
	const uint64_t end = address + owned->second;
	memory_syscall(SYS_munmap, address, owned->second);
	state->shared_views.erase(state->shared_views.lower_bound(address), state->shared_views.lower_bound(end));
	state->mappings.erase(state->mappings.lower_bound(address), state->mappings.lower_bound(end));
	++state->mapping_changes;
	state->api_traps.erase(state->api_traps.lower_bound(address), state->api_traps.lower_bound(end));
	state->last_trap = state->api_traps.end();
	state->image_allocations.erase(owned);
}

std::pair<uint64_t, uint64_t> NativeProcess::stack_bounds() const
{
	// Set once when the process is made, so a guest that runs on may be asked about them, as VirtualQuery beside the turn does.
	return {state->initial_stack_top - state->initial_stack_size, state->initial_stack_top};
}

bool NativeProcess::active() const
{
	state->require_stopped();
	return state->side().active_call;
}

void NativeProcess::abandon_call()
{
	state->require_stopped();
	if (!state->side().active_call || !state->side().awaiting_api)
		throw std::runtime_error("native abandonment requires a pending API call");
	// Termination never resumes any suspended guest caller.
	state->side().callbacks.clear();
	state->side().callback_cleanups.clear();
	state->side().active_call=false;
	state->side().awaiting_api=false;
	state->side().awaiting_syscall=false;
}

void NativeProcess::end_call()
{
	if (!gone())
		settle_call();
	if (parallel() && !state->side().stopped) {
		auto &child = *state->child;
		child.pause_task();
		settle_window(child.pid());
		int discarded;
		while (child.take_stop(child.pid(), discarded)) {}
		state->side().stopped = true;
	}
	// With the guest gone (the deadline ended it) there is only the bookkeeping of the call left to drop.
	if (state->child && state->child->pid() != -1)
		state->require_stopped();
	state->side().callbacks.clear();
	state->side().callback_cleanups.clear();
	state->side().active_call=false;
	state->side().awaiting_api=false;
	state->side().awaiting_syscall=false;
	state->side().translated_words.reset();
	state->side().outer_translated.clear();
}

uint64_t NativeProcess::return_gate() const
{
	return state->mode == NativeMode::x86 ? state->return_gate : state->child->gate;
}

bool NativeProcess::callback_boundary(uint64_t address) const
{
	return address == return_gate() || (state->request_gate && address == state->atomic_gate + served_stub::gate_offset(raven_gate_request_return));
}

bool NativeProcess::callback_in_stub(size_t index) const
{
	if (index >= state->side().callbacks.size())
		throw std::runtime_error("native callback origin beyond the nesting");
	return state->side().callbacks[index].registers.orig_rax == stub_callback;
}

// Leaves a request for the guest that waits in the stub of its call.
static void leave_request(uint64_t *block, uint64_t stub, uint64_t function, std::span<const uint64_t> arguments)
{
	uint64_t *const slots = block + request_slot;
	slots[0] = stub;
	slots[1] = function;
	for (size_t index = 0; index < request_arguments; ++index)
		slots[2 + index] = index < arguments.size() ? arguments[index] : 0;
	block[11] = 3;
}

uint64_t NativeProcess::run_in_stub(uint64_t function, std::span<const uint64_t> arguments)
{
	// A routine of the runtime's own, which calls nothing: the guest runs it and waits again, and this thread waits for it meanwhile.
	const uint64_t stub = waiting.trap - state->served_stub_size;
	agent::note(waiting.task, "in stub", waiting.held);
	leave_request(waiting.block, stub, function, arguments);
	__atomic_store_n(&waiting.block[0], uint64_t(0), __ATOMIC_RELEASE);
	if (waiting.held) {
		if (agent::request(state->guest_resume(), waiting.task, nullptr, nullptr) == -1)
			throw std::runtime_error("cannot resume a native guest task for a request");
		forget_registers();
		waiting.held = false;
		state->side().stopped = false;
	}
	waiting.ran = true;
	const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	for (unsigned spins = 1; __atomic_load_n(&waiting.block[0], __ATOMIC_ACQUIRE) != stub + 1; ++spins) {
		__builtin_ia32_pause();
		if (spins % 256)
			continue;
		// A stub that had waited too long before the request came stands at its own breakpoint, and goes on from there.
		int status = 0;
		if (agent::wait(waiting.task, &status, WNOHANG | __WALL) == waiting.task) {
			if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP || agent::request(state->guest_resume(), waiting.task, nullptr, nullptr) == -1)
				throw std::runtime_error("a native guest stopped while it carried out a request of the runtime");
		} else if (spins % 4096 == 0 && std::chrono::steady_clock::now() >= limit) {
			throw std::runtime_error("a native guest did not carry out a request of the runtime");
		}
	}
	return waiting.block[request_slot + 1];
}

uint64_t NativeProcess::thread_base() const
{
	state->require_stopped();
	if (waiting.task) {
		// The block a call waits in belongs to one thread, whose block of the environment was recorded with it.
		static thread_local const uint64_t *block = nullptr;
		static thread_local uint64_t base = 0;
		if (block != waiting.block) {
			std::lock_guard memory(state->memory_lock);
			const auto found = state->served_owners.find(waiting.block);
			if (found == state->served_owners.end())
				throw std::runtime_error("a waiting call has no thread-block owner");
			block = waiting.block;
			base = found->second;
		}
		return base;
	}
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	return registers.gs_base;
}

uint64_t NativeProcess::api_stack_pointer() const
{
	if (probing)
		throw ApiProbed{};
	state->require_stopped();
	if (waiting.task)
		return waiting.stack;
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	return registers.rsp;
}

uint64_t NativeProcess::result_register() const
{
	state->require_stopped();
	if (waiting.task && waiting.answered)
		return waiting.block[10];
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	return registers.rax;
}

user_regs_struct NativeProcess::general_registers() const
{
	state->require_stopped();
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	return registers;
}

size_t NativeProcess::callback_depth() const
{
	return state->side().callbacks.size();
}

NativeContext NativeProcess::callback_origin(size_t index) const
{
	state->require_stopped();
	if (index >= state->side().callbacks.size())
		throw std::runtime_error("native callback origin beyond the nesting");
	NativeContext origin = state->side().callbacks[index];
	origin.xstate = context().xstate;
	return origin;
}

uint64_t NativeProcess::callback_stack(size_t index) const
{
	if (index >= state->side().callbacks.size())
		throw std::runtime_error("native callback origin beyond the nesting");
	return state->side().callbacks[index].registers.rsp;
}

void NativeProcess::trace_instructions(size_t count, std::function<void(uint64_t)> sink)
{
	state->require_stopped();
	state->steps_left = count;
	state->step_sink = std::move(sink);
}

void NativeProcess::watch_write(uint64_t address)
{
	state->require_stopped();
	const pid_t pid = state->child->pid();
	const auto poke = [&](size_t index, uint64_t value) {
		const long offset = long(offsetof(struct user, u_debugreg)) + long(index * sizeof(unsigned long));
		if (agent::request(PTRACE_POKEUSER, pid, reinterpret_cast<void *>(offset), reinterpret_cast<void *>(value)) == -1)
			throw std::runtime_error("cannot program the debug registers");
	};
	poke(7, 0);
	if (!address)
		return;
	poke(0, address);
	// Local enable of slot 0, write trigger (01) and eight-byte length (10 on x86-64, encoded as 0b10).
	poke(7, 1 | (1ULL << 16) | (2ULL << 18));
}

NativeThreadState NativeProcess::save_thread(bool snapshot_registers) const
{
	if (!parallel() || state->side().stopped)
		state->require_stopped();
	const bool in_task = parallel() && !snapshot_registers;
	NativeThreadState saved = state->side();
	saved.context = {};
	if (saved.stopped) {
		if (in_task)
			trace(PTRACE_GETREGS, state->child->pid(), &saved.context.registers);
		else
			saved.context = context();
	}
	if (!saved.stopped && state->mode == NativeMode::x86) {
		saved.context.registers.fs = saved.fs_selector;
		saved.context.registers.fs_base = saved.fs_base;
	}
	saved.task = parallel() ? state->child->pid() : 0;
	saved.context_in_task = in_task;
	if (!parallel()) {
		const agent::GuestSelector guest = agent::guest_selector(state->child->pid());
		saved.linux_selector = guest.selector;
		saved.linux_stop = guest.stop;
	}
	return saved;
}

void NativeProcess::load_thread(const NativeThreadState &thread)
{
	// With one host thread for all, whether the guest is stopped belongs to the process; with a task for each thread, to the thread.
	bool stopped = true;
	if (parallel()) {
		if (thread.task <= 0)
			throw std::runtime_error("native thread has no execution task");
		stopped = thread.stopped;
	} else {
		state->require_stopped();
		stopped = state->side().stopped;
	}
	// The thread's state goes to the calling host thread's own slot, where only this host thread reads and changes it.
	slot.process = state->id;
	slot.state = thread;
	slot.state.context = {};
	slot.state.stopped = stopped;
	if (!parallel())
		slot.state.task = 0;
	if (stopped && !thread.context_in_task)
		set_context(thread.context);
	if (!parallel())
		agent::set_guest_selector(state->child->pid(), {thread.linux_selector, thread.linux_stop});
	state->slice_started = std::chrono::steady_clock::now();
	if (state->mode == NativeMode::x86) {
		slot.state.fs_selector = uint32_t(thread.context.registers.fs);
		slot.state.fs_base = thread.context.registers.fs_base;
	}
}

NativeThreadState NativeProcess::new_thread(uint64_t stack_top, uint64_t teb)
{
	settle_call();
	struct SelectedTask {
		State &state;
		pid_t previous;
		bool stopped;
		~SelectedTask()
		{
			if (state.child->pid() != -1)
				state.child->set_pid(previous);
			state.side().stopped = stopped;
			forget_registers();
		}
	} selected{*state, state->child->pid(), state->side().stopped};
	// Registered waits can create a callback while every guest runs. Clone from the stopped administrative task then.
	if (parallel() && !state->side().stopped) {
		state->child->set_pid(state->memory_task);
		state->side().stopped = true;
	}
	state->require_stopped();
	NativeThreadState thread{};
	thread.context = context();
	clear_vectors(thread.context.xstate);
	if (state->mode == NativeMode::x86) {
		// Every thread owns an LDT entry, so a switch only reloads registers.
		const uint32_t entry = state->ldt_entries++;
		install_segment(entry, teb);
		thread.context.registers.fs = entry * 8 + 7;
		thread.context.registers.fs_base = teb;
	} else {
		thread.context.registers.gs_base = teb;
		// The first thread's FS may hold its C library's thread block, which is not the new thread's (see bootstrap_linux.c).
		thread.context.registers.fs_base = 0;
	}
	thread.stack_top = stack_top;
	if (parallel() && state->served_handler)
		make_served_block(teb, thread.served_guest, thread.served_block);
	else if (state->served_guest32)
		place_served_block(teb, state->served_guest32);
	// A guest whose tasks are in the agent's hands has its threads started by the agent, untraced; any host thread can drive them.
	if (parallel())
		thread.task = state->agent_holds ? agent_thread(stack_top) : state->child->clone_task(stack_top);
	// The task goes to the host thread that will serve it, which takes over its tracing.
	if (parallel() && threaded_host() && !state->agent_holds)
		hand_task(thread.task);
	if (state->mode == NativeMode::x64)
		bind_linux_thread(teb, thread.task);
	bind_waiting_thread(teb, thread.task);
	return thread;
}


bool NativeProcess::parallel() const
{
	return state->child->execution_descriptor() >= 0;
}

bool NativeProcess::stopped() const
{
	return state->side().stopped;
}

bool NativeProcess::gone() const
{
	return !state->child || state->child->pid() == -1;
}

int NativeProcess::execution_descriptor() const
{
	return state->child->execution_descriptor();
}

void NativeProcess::drain_execution()
{
	state->child->drain_execution();
}

void NativeProcess::set_execution_wait(std::function<void(std::function<bool()>, std::chrono::steady_clock::time_point)> wait)
{
	state->execution_wait = std::move(wait);
}

void NativeProcess::set_execution_turn(std::function<void(std::function<bool()>)> turn)
{
	state->execution_turn = std::move(turn);
}

void NativeProcess::set_concurrent_served(std::function<std::optional<uint64_t>(uint64_t, const uint64_t *)> alone)
{
	state->concurrent_served = std::move(alone);
}

void NativeProcess::set_concurrent_queued(std::function<std::optional<uint64_t>(uint64_t, const uint64_t *)> alone)
{
	state->concurrent_queued = std::move(alone);
}

bool NativeProcess::set_drawing(Drawing draw)
{
	// A host thread that sleeps while its guest runs hears of a drawing through its bell alone.
	if (!parallel() || state->mode != NativeMode::x64 || !agent::bells())
		return false;
	std::lock_guard memory(state->memory_lock);
	state->drawing = std::move(draw);
	for (const auto &[block, teb] : state->served_owners)
		block[DrawingQueue::present] = block[DrawingQueue::enabled] = 1;
	return true;
}

bool NativeProcess::draw_left(uint64_t *block, bool alone)
{
	if (!block || !block[DrawingQueue::present])
		return true;
	uint64_t tail = block[DrawingQueue::tail];
	if (__atomic_load_n(&block[DrawingQueue::head], __ATOMIC_ACQUIRE) == tail)
		return true;
	bool given = false;
	return state->drawing([&]() -> const uint64_t * {
		// The guest may use a record again once the next one is asked for.
		if (std::exchange(given, false))
			__atomic_store_n(&block[DrawingQueue::tail], ++tail, __ATOMIC_RELEASE);
		const uint64_t head = __atomic_load_n(&block[DrawingQueue::head], __ATOMIC_ACQUIRE);
		if (head == tail)
			return nullptr;
		if (head - tail > DrawingQueue::capacity)
			throw std::runtime_error("a thread's drawing exceeds its ring");
		given = true;
		return block + DrawingQueue::records + (tail % DrawingQueue::capacity) * DrawingQueue::words;
	}, alone);
}

void NativeProcess::set_concurrent_service(std::function<std::optional<uint64_t>(uint64_t, uint64_t, const uint64_t *)> alone)
{
	state->concurrent_service = std::move(alone);
}

void NativeProcess::set_service_landing(uint64_t landing)
{
	state->service_landing = landing;
}

// With RAVEN_CYCLES, a guest goes on from a system call the runtime answered through the landing, which stamps the moment in its block
// before it goes to `rip`.
static void land(uint64_t *served, uint64_t landing, uint64_t number, unsigned long long &rip)
{
	if (!served || !landing)
		return;
	served[served_stub::service_landing_target] = rip;
	served[served_stub::service_last] = number;
	rip = landing;
}

bool NativeProcess::serve_service_alone(pid_t task)
{
	uint64_t *const held = state->concurrent_service ? agent::block_of(task) : nullptr;
	user_regs_struct registers{};
	if (!held || agent::request(PTRACE_GETREGS, task, nullptr, &registers) == -1)
		return false;
	auto &cycles = CallCycles::instance();
	uint64_t *const served = cycles.enabled() ? state->served_block_of(registers.gs_base) : nullptr;
	const uint64_t since = __rdtsc(), number = registers.orig_rax;
	// Argument one is in R10, as SYSCALL takes RCX for itself.
	const uint64_t arguments[]{registers.r10, registers.rdx, registers.r8, registers.r9, registers.rsp};
	const auto result = state->concurrent_service(registers.rip, number, arguments);
	if (!result)
		return false;
	if (cycles.enabled()) {
		uint64_t *const stamps = held + agent::cycle_stamps;
		cycles.signalled(served, stamps, number);
		cycles.answered(stamps, number, cycles.seen(stamps, number, since), true);
		land(served, state->service_landing, number, registers.rip);
	}
	registers.rax = *result;
	registers.rcx = registers.r10;
	registers.orig_rax = uint64_t(-1);
	if (agent::request(PTRACE_SETREGS, task, nullptr, &registers) == -1 ||
		agent::request(state->guest_resume(), task, nullptr, nullptr) == -1)
		throw std::runtime_error("cannot resume a native guest task after a system call answered beside the turn");
	return true;
}

// The call this host thread serves beside the turn while its guest runs in the stub, and whether the guest did something for it.
struct ServedBeside {
	uint64_t *block = nullptr;
	uint64_t stub = 0;
	bool asked = false;
};
static thread_local ServedBeside served_beside;

std::optional<int64_t> NativeProcess::transfer_beside(bool write, int descriptor, uint64_t address, size_t size)
{
	auto &call = served_beside;
	if (!call.block || !state->agent_task || state->mode != NativeMode::x64)
		return std::nullopt;
	const pid_t task = state->child->pid();
	const uint64_t arguments[]{uint64_t(write ? SYS_write : SYS_read), uint64_t(descriptor), address, size};
	leave_request(call.block, call.stub, state->agent_page + agent::transfer(), arguments);
	call.asked = true;
	__atomic_store_n(&call.block[0], uint64_t(0), __ATOMIC_RELEASE);
	// No system writes 16 bytes in a nanosecond, so a long write leaves this thread nothing to look at for at least that time, and the
	// processor's other half to the guest. A sleep as short as that needs a timer that is not rounded up.
	if (constexpr size_t longest_spun = 512 << 10; write && size >= longest_spun) {
		static thread_local const int exact = ::prctl(PR_SET_TIMERSLACK, 1UL);
		if (!exact)
			std::this_thread::sleep_for(std::chrono::nanoseconds(std::min<size_t>(size / 16, 1000000)));
	}
	for (unsigned looks = 1; __atomic_load_n(&call.block[0], __ATOMIC_ACQUIRE) != call.stub + 1; ++looks) {
		__builtin_ia32_pause();
		if (looks % 256)
			continue;
		// A stub that had waited too long before the request came stands at its own breakpoint, and goes on from there.
		int status = 0;
		if (agent::wait(task, &status, WNOHANG | __WALL) == task) {
			if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGTRAP || agent::request(state->guest_resume(), task, nullptr, nullptr) == -1)
				throw std::runtime_error("a native guest stopped while it read or wrote a file");
		} else if (looks >= 16384) {
			// The bytes come from a disk.
			std::this_thread::sleep_for(std::chrono::microseconds(50));
		}
	}
	return int64_t(call.block[request_slot + 1]);
}

bool NativeProcess::serve_alone(uint64_t *block, bool stopped)
{
	if (!block || !state->concurrent_served)
		return false;
	const uint64_t stub = __atomic_load_n(&block[0], __ATOMIC_ACQUIRE);
	// What the thread drew before the call comes first; the guest may have left nothing else, and goes on.
	if (!draw_left(block, true))
		return false;
	if (!stub)
		return true;
	// A completion (the low bit) goes the usual way. The guest spins in its stub, served or called, and takes the answer as from any.
	if (stub & 1)
		return false;
	// The calls the thread queued before this one come first; one that needs the turn leaves this one to the turn, which drains them.
	if (block[ServedQueue::enabled] && !drain_queued_alone(block))
		return false;
	const uint64_t since = __rdtsc();
	served_beside = stopped ? ServedBeside{} : ServedBeside{block, stub};
	const auto result = state->concurrent_served(stub, block + 1);
	const bool asked = std::exchange(served_beside, {}).asked;
	if (!result) {
		// The guest is back in its stub after what it did; the call is still to be served.
		if (asked)
			__atomic_store_n(&block[0], stub, __ATOMIC_RELEASE);
		return false;
	}
	block[10] = *result;
	block[11] = 0;
	auto &cycles = CallCycles::instance();
	if (cycles.enabled())
		cycles.answered(block, stub, cycles.seen(block, stub, since), true);
	__atomic_store_n(&block[0], 0, __ATOMIC_RELEASE);
	return true;
}

bool NativeProcess::serve_stopped_alone(pid_t task, int status, uint64_t *block, const std::function<bool()> &held)
{
	// A guest whose host thread was asleep spins in its stub until it stops at the breakpoint of a long wait, and goes back to looking at
	// its block when let go on: a call that needs nothing of the runtime is answered there as well, without the turn.
	if (!block || status < 0 || !WIFSTOPPED(status))
		return false;
	if (WSTOPSIG(status) == (SIGTRAP | 0x80))
		return serve_service_alone(task);
	if (WSTOPSIG(status) != SIGTRAP)
		return false;
	const uint64_t stub = __atomic_load_n(&block[0], __ATOMIC_ACQUIRE);
	user_regs_struct registers{};
	if (!stub) {
		// The call was answered while the guest went on from spinning to the breakpoint of its stub's wait. Only this thread answers its
		// block, beside the turn or in it, so nothing of the call is left: the turn would only let the guest go on (see the stop at a stub's
		// wait in resume), and the host thread does that here without it. The stubs are set once, before any guest thread runs.
		if (agent::request(PTRACE_GETREGS, task, nullptr, &registers) == -1 || registers.rip - 1 < state->served_wait_offset ||
			!std::binary_search(state->call_stubs.begin(), state->call_stubs.end(), registers.rip - 1 - state->served_wait_offset))
			return false;
		if (held && held())
			return false;
		if (agent::request(state->guest_resume(), task, nullptr, nullptr) == -1)
			throw std::runtime_error("cannot resume a native guest task after a call answered beside the turn");
		return true;
	}
	if ((stub & 1) || agent::request(PTRACE_GETREGS, task, nullptr, &registers) == -1 || registers.rip != stub + served_stub::wait() + 1 ||
		!serve_alone(block, true))
		return false;
	if (held && held())
		return false;
	if (agent::request(state->guest_resume(), task, nullptr, nullptr) == -1)
		throw std::runtime_error("cannot resume a native guest task after a call answered beside the turn");
	return true;
}

void NativeProcess::set_execution_park(std::function<int(pid_t, std::chrono::steady_clock::time_point, const uint64_t *)> park)
{
	state->execution_park = std::move(park);
}

// A failed wait as its message tells it: the task, whether the agent held it, and the error.
static std::string waited_wrong(const char *what, pid_t task)
{
	const int error = errno;
	return std::string(what) + " " + std::to_string(task) + (agent::held(task) ? " held" : " traced") + ": " + std::strerror(error);
}

int NativeProcess::wait_task(pid_t task, std::chrono::steady_clock::time_point deadline, const std::function<bool()> &interrupted,
	const uint64_t *block)
{
	// The calling host thread traces the task. A stop usually comes within microseconds, so the task is polled a little before the thread
	// sleeps; the sleep ends at the stop, at the deadline, or when another thread interrupts it to have something done to the task.
	// A call the guest leaves in its block comes sooner still and stops nothing: the block is looked at between the polls.
	// Only a few threads poll at a time, half as many as there are processors: a program with hundreds of threads would otherwise
	// keep every processor polling, and the guests they wait for would not get to run.
	static std::atomic<unsigned> polling{0};
	static const unsigned pollers = std::max(1u, std::thread::hardware_concurrency() / 2);
	struct Poller {
		const bool polls = polling.fetch_add(1, std::memory_order_relaxed) < pollers && !warm_waiting();
		~Poller() { polling.fetch_sub(1, std::memory_order_relaxed); }
	} poller;
	// A call that comes at all while its host thread watches comes at once: polling for longer than the sleep and the wake it would save
	// take, some microseconds, opened no program sooner and took processor time from the guests that run. A guest that left a drawing
	// draws again soon, and each sleep in between may move its host thread to a processor that shares its core.
	static thread_local bool drew = false;
	const unsigned most = std::exchange(drew, false) ? 60 : 3;
	const unsigned rounds = spin::rounds(64);
	const uint32_t *const stop = block ? agent::stop_word(task) : nullptr;
	// A drawing the guest left counts as a call: the calling thread draws it while the guest goes on.
	const bool draws = block && block[DrawingQueue::present];
	const auto left = [&] {
		drew = draws && __atomic_load_n(&block[DrawingQueue::head], __ATOMIC_SEQ_CST) != block[DrawingQueue::tail];
		return drew || __atomic_load_n(&block[0], __ATOMIC_SEQ_CST);
	};
	for (unsigned polls = poller.polls ? 0 : most - 1;; ++polls) {
		if (block && polls < most)
			for (unsigned looks = 0; looks < rounds; ++looks) {
				if (left())
					return -4;
				if (stop && __atomic_load_n(stop, __ATOMIC_ACQUIRE) == agent::posted)
					break;
				__builtin_ia32_pause();
			}
		int status = 0;
		pid_t result = 0;
		// A host thread that sleeps for a held task hangs out its bell, and the agent's routine that rings it: the guest's next call
		// wakes it at once instead of when the stub's spin ends (see gates.S). The bell goes up before the block is looked at again, and
		// the stub leaves its call before it looks for the routine, both with full barriers, so a call that comes meanwhile is seen by
		// one side or rung by the other.
		static_assert(served_stub::bell * 8 == 160 && served_stub::ring * 8 == 168 && served_stub::bell > ServedQueue::gl_elements &&
			served_stub::ring < ServedQueue::records, "the stub's offsets of the bell are written into its code");
		const uint64_t ring = block && polls >= most && agent::bells() ? agent::ring(task) : 0;
		if (ring) {
			auto *const words = const_cast<uint64_t *>(block);
			__atomic_store_n(&words[served_stub::bell], uint64_t(1), __ATOMIC_RELAXED);
			__atomic_store_n(&words[served_stub::ring], ring, __ATOMIC_SEQ_CST);
			if (left())
				result = -1, errno = EINTR;
			else
				result = agent::wait(task, &status, __WALL, reinterpret_cast<uint32_t *>(&words[served_stub::bell]));
			const int error = errno;
			__atomic_store_n(&words[served_stub::ring], uint64_t(0), __ATOMIC_RELAXED);
			__atomic_store_n(&words[served_stub::bell], uint64_t(0), __ATOMIC_RELEASE);
			errno = error;
		} else {
			// A host thread without a bell would not hear of a drawing: the guest makes its calls while it sleeps.
			auto *const enabled = draws && polls >= most ? const_cast<uint64_t *>(&block[DrawingQueue::enabled]) : nullptr;
			if (enabled)
				__atomic_store_n(enabled, uint64_t(0), __ATOMIC_SEQ_CST);
			// The stub of a 32-bit guest that finds the bell up stops at once, which wakes this thread (see raven_served_calls32).
			auto *const up = block && polls >= most ? const_cast<uint64_t *>(&block[served_stub::bell]) : nullptr;
			if (up)
				__atomic_store_n(up, uint64_t(1), __ATOMIC_SEQ_CST);
			if (up && left())
				result = -1, errno = EINTR;
			else
				result = agent::wait(task, &status, polls < most ? WNOHANG | __WALL : __WALL);
			const int error = errno;
			if (up)
				__atomic_store_n(up, uint64_t(0), __ATOMIC_RELEASE);
			if (enabled)
				__atomic_store_n(enabled, uint64_t(1), __ATOMIC_RELEASE);
			errno = error;
		}
		if (result == task)
			return status;
		if (result == -1 && errno != EINTR)
			throw std::runtime_error(waited_wrong("cannot wait for a native guest task", task));
		if (block && left())
			return -4;
		if (interrupted && interrupted())
			return -3;
		if (std::chrono::steady_clock::now() >= deadline)
			return -1;
		if (polls == most - 1) {
			// The next wait sleeps: an alarm ends it at the deadline.
			const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - std::chrono::steady_clock::now()).count();
			itimerspec alarm{};
			alarm.it_value.tv_sec = left / 1000000000;
			alarm.it_value.tv_nsec = std::max<long long>(left % 1000000000, 1);
			timer_settime(wait_timer(), 0, &alarm, nullptr);
		}
	}
}

void NativeProcess::interrupt_host(pid_t host_thread)
{
	if (host_thread > 0)
		::syscall(SYS_tgkill, ::getpid(), host_thread, SIGRTMIN + 5);
}

void NativeProcess::hand_task(pid_t task)
{
	// A task in the agent's hands has no tracer to change.
	if (agent::held(task))
		return;
	// The task waits in pause() at the runtime's gate, without a tracer, until the host thread that will serve it takes it. A task handed
	// over stopped by a signal would be left in a group stop, which a tracer that seized it cannot resume reliably.
	const uint64_t gate = state->child->gate;
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, task, &registers);
	registers.rip = gate + 1;
	registers.cs = 0x33;
	registers.ss = 0x2b;
	registers.rax = SYS_pause;
	registers.orig_rax = uint64_t(-1);
	trace(PTRACE_SETREGS, task, &registers);
	trace(PTRACE_SYSCALL, task);
	for (;;) {
		int status = 0;
		const pid_t result = waitpid(task, &status, __WALL);
		if (result == -1 && errno == EINTR)
			continue;
		if (result != task || !WIFSTOPPED(status) || WSTOPSIG(status) != (SIGTRAP | 0x80))
			throw std::runtime_error("a native guest task did not enter its handover wait");
		break;
	}
	if (agent::request(PTRACE_DETACH, task, nullptr, nullptr) == -1)
		throw std::runtime_error("cannot hand a native guest task to its host thread: " + std::string(std::strerror(errno)));
	forget_registers();
}

void NativeProcess::adopt_task(pid_t task)
{
	if (agent::held(task))
		return;
	if (agent::request(PTRACE_SEIZE, task, nullptr,
			reinterpret_cast<void *>(PTRACE_O_EXITKILL | PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACECLONE | PTRACE_O_TRACESECCOMP)) == -1)
		throw std::runtime_error("cannot take a native guest task: " + std::string(std::strerror(errno)));
	if (agent::request(PTRACE_INTERRUPT, task, nullptr, nullptr) == -1)
		throw std::runtime_error("cannot stop a native guest task");
	for (;;) {
		int status = 0;
		const pid_t result = waitpid(task, &status, __WALL);
		if (result == -1 && errno == EINTR)
			continue;
		if (result != task || !WIFSTOPPED(status))
			throw std::runtime_error("a native guest task did not stop for its host thread");
		if ((status >> 16) == PTRACE_EVENT_STOP)
			break;
	}
	// The interrupted pause() is not taken up again: the task stands after the gate's system call, as after any other.
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, task, &registers);
	registers.orig_rax = uint64_t(-1);
	registers.rax = 0;
	trace(PTRACE_SETREGS, task, &registers);
	forget_registers();
}

static int wait_own_task(pid_t task)
{
	for (;;) {
		int status = 0;
		const pid_t result = agent::wait(task, &status, __WALL);
		if (result == task)
			return status;
		if (result == -1 && errno != EINTR)
			throw std::runtime_error(waited_wrong("cannot wait for a native guest task to stop as asked", task));
	}
}

int NativeProcess::pause_own_task(pid_t task)
{
	// A task in the agent's hands is untraced: a SIGSTOP would stop its whole process, the service thread with it.
	if (agent::stop_read(task))
		agent::tell(task, "STOPPED ALREADY");
	if (agent::interrupt(task) != 0)
		throw std::runtime_error("cannot interrupt own native task " + std::to_string(task) + ": " + std::strerror(errno));
	const int status = wait_own_task(task);
	if (!WIFSTOPPED(status))
		throw std::runtime_error("native task ended while being suspended");
	if (WSTOPSIG(status) != SIGSTOP) {
		// Its own trap won the race. Drain the pending signal without losing the trap or its fault information.
		siginfo_t info{};
		trace(PTRACE_GETSIGINFO, task, &info);
		trace(PTRACE_SYSEMU, task);
		const int interrupted = wait_own_task(task);
		if (!WIFSTOPPED(interrupted) || WSTOPSIG(interrupted) != SIGSTOP)
			throw std::runtime_error("native task did not receive its suspend interrupt");
		trace(PTRACE_SETSIGINFO, task, &info);
	}
	settle_window(task);
	forget_registers();
	return status;
}

// Whoever works on a task from outside its call, as a pause does, sees it where it is and does not settle the call it waits for.
struct LeaveWaiting {
	pid_t task = std::exchange(waiting.task, 0);
	~LeaveWaiting() { waiting.task = task; }
};

void NativeProcess::hold_call(pid_t task)
{
	agent::note(task, "hold", (waiting.task ? 1 : 0) | (waiting.held ? 2 : 0) | (held_in_stub ? 4 : 0) | (agent::stop_read(task) ? 8 : 0) | (waiting.answered ? 16 : 0) | (waiting.ran ? 32 : 0));
	if (waiting.task) {
		if (!waiting.held) {
			const LeaveWaiting leave;
			pause_own_task(leave.task);
			waiting.held = true;
		}
		return;
	}
	// The host thread may have seen the call in the block and not taken it up yet: the task then runs in its stub all the same.
	user_regs_struct registers{};
	if (held_in_stub || agent::request(PTRACE_GETREGS, task, nullptr, &registers) == 0)
		return;
	pause_own_task(task);
	held_in_stub = true;
}

// A task reaped already: the process ended under its call (ExitProcess from a callback the call ran, as a TLS callback during
// LoadLibrary does), so there is no call left to settle or hold.
static bool task_reaped(pid_t task)
{
	return ::kill(task, 0) != 0 && errno == ESRCH;
}

// A stub that rings its host thread's bell calls the agent's routine for it (raven_agent_ring), which keeps RCX, RDX, RDI and RSI on the
// stack around its system call. A task paused inside it leaves there for the stub's breakpoint: its stack goes back to the stub's frame,
// and each of the four comes from the stack while the routine still holds it there.
static void leave_ring(user_regs_struct &registers, uint64_t ring, uint64_t stack, const std::function<uint64_t(uint64_t)> &word)
{
	if (registers.rip < ring || registers.rip >= ring + agent::ring_size())
		return;
	unsigned long long *const kept[] = {&registers.rcx, &registers.rdx, &registers.rdi, &registers.rsi};
	for (size_t index = 0; index < std::size(kept); ++index) {
		const uint64_t slot = stack - 16 - index * 8;
		if (registers.rsp <= slot)
			*kept[index] = word(slot);
	}
	registers.rsp = stack;
}

void NativeProcess::settle_call()
{
	if (!waiting.task)
		return;
	const WaitingCall call = waiting;
	agent::note(call.task, "settle", call.held);
	waiting.task = 0;
	if (task_reaped(call.task)) {
		forget_registers();
		return;
	}
	if (!call.held)
		pause_own_task(call.task);
	// The task stands at the breakpoint its stub falls back to, with the registers the caller left: the call goes on as one that
	// stopped there. One answered already returns from there with its answer.
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, call.task, &registers);
	if (state->agent_task)
		leave_ring(registers, state->agent_page + agent::ring(), call.stack, [&](uint64_t address) {
			uint64_t value = 0;
			if (!read_alone(address, &value, sizeof value))
				throw std::runtime_error("cannot read the stack of a native guest task that rang its bell");
			return value;
		});
	registers.rip = call.trap + 1;
	registers.orig_rax = uint64_t(-1);
	if (call.answered)
		registers.rax = call.block[10];
	if (call.ran) {
		registers.rcx = call.words[0];
		registers.rdx = call.words[1];
		registers.r8 = call.words[2];
		registers.r9 = call.words[3];
		user_fpregs_struct vectors{};
		trace(PTRACE_GETFPREGS, call.task, &vectors);
		for (size_t index = 0; index < 4; ++index)
			std::memcpy(reinterpret_cast<uint8_t *>(vectors.xmm_space) + index * 16, &call.floats[index], 8);
		trace(PTRACE_SETFPREGS, call.task, &vectors);
	}
	trace(PTRACE_SETREGS, call.task, &registers);
	CallCycles::instance().answered(call.block, call.trap - state->served_stub_size, call.seen);
	__atomic_store_n(&call.block[0], uint64_t(0), __ATOMIC_RELEASE);
	state->side().stopped = true;
	++state->call_settles;
}

bool NativeProcess::call_waiting() const
{
	return waiting.task != 0;
}

NativeContext NativeProcess::task_context(pid_t task)
{
	const LeaveWaiting leave;
	NativeContext result{};
	trace(PTRACE_GETREGS, task, &result.registers);
	result.xstate.resize(65536);
	iovec buffer{result.xstate.data(), result.xstate.size()};
	if (agent::request(PTRACE_GETREGSET, task, reinterpret_cast<void *>(NT_X86_XSTATE), &buffer) == -1)
		throw std::runtime_error("host cannot expose native XSTATE");
	result.xstate.resize(buffer.iov_len);
	return result;
}

void NativeProcess::set_task_registers(pid_t task, const user_regs_struct &registers)
{
	const LeaveWaiting leave;
	trace(PTRACE_SETREGS, task, const_cast<user_regs_struct *>(&registers));
}

void NativeProcess::set_task_xstate(pid_t task, std::span<const uint8_t> xstate)
{
	const LeaveWaiting leave;
	iovec buffer{const_cast<uint8_t *>(xstate.data()), xstate.size()};
	if (agent::request(PTRACE_SETREGSET, task, reinterpret_cast<void *>(NT_X86_XSTATE), &buffer) == -1)
		throw std::runtime_error("host cannot set native XSTATE");
}

void NativeProcess::arm_host_thread()
{
	wait_timer();
}

pid_t NativeProcess::administrative_task() const
{
	return state->memory_task;
}

void NativeProcess::stop_thread(const NativeThreadState &thread)
{
	if (parallel() && thread.task > 0 && thread.task != state->child->pid()) {
		state->child->stop_task(thread.task);
		drain_queued_calls(true);
	}
}

void NativeProcess::pause_thread(NativeThreadState &thread)
{
	if (!parallel() || thread.stopped)
		return;
	if (thread.task <= 0)
		throw std::runtime_error("native thread has no execution task");
	auto &child = *state->child;
	const pid_t caller = child.pid();
	const bool stopped = state->side().stopped;
	try {
		child.set_pid(thread.task);
		child.pause_task();
		settle_window(thread.task);
		state->side().stopped = true;
		drain_queued_calls(true);
		forget_registers();
		thread.context = context();
	} catch (...) {
		child.set_pid(caller);
		state->side().stopped = stopped;
		forget_registers();
		throw;
	}
	child.set_pid(caller);
	state->side().stopped = stopped;
	forget_registers();
}

void NativeProcess::set_thread_registers(NativeThreadState &thread, const user_regs_struct &registers)
{
	thread.context.registers = registers;
	if (!parallel() || (thread.stopped && !thread.context_in_task))
		return;
	if (thread.task <= 0)
		throw std::runtime_error("native thread has no execution task");
	auto &child = *state->child;
	const pid_t caller = child.pid();
	const bool stopped = state->side().stopped;
	try {
		child.set_pid(thread.task);
		state->side().stopped = true;
		forget_registers();
		trace(PTRACE_SETREGS, child.pid(), &thread.context.registers);
	} catch (...) {
		child.set_pid(caller);
		state->side().stopped = stopped;
		forget_registers();
		throw;
	}
	child.set_pid(caller);
	state->side().stopped = stopped;
	forget_registers();
}

void NativeProcess::enter_fault_dispatch()
{
	state->require_stopped();
	if (!state->side().active_call || state->side().awaiting_api || state->side().awaiting_syscall || state->mode != NativeMode::x64)
		throw std::runtime_error("native fault dispatch requires a stopped x64 call");
	state->side().awaiting_api = true;
	state->side().pending_cleanup = 0;
}

void NativeProcess::redirect(const NativeContext &target, size_t depth)
{
	state->require_stopped();
	if (!state->side().active_call || !state->side().awaiting_api || depth > state->side().callbacks.size())
		throw std::runtime_error("native redirection requires a pending API call");
	set_context(target);
	state->side().callbacks.resize(depth);
	state->side().callback_cleanups.resize(depth);
	state->side().awaiting_api = false;
	state->side().awaiting_syscall = false;
}

const ProcessorProfile &NativeProcess::processor() const
{
	return state->processor;
}

NativeMode NativeProcess::mode() const
{
	return state->mode;
}

void NativeProcess::set_teb(uint64_t base)
{
	state->require_stopped();
	install_segment(0, base);
	// LDT index 0, table indicator 1, requested privilege level 3.
	state->side().fs_selector = 7;
	state->side().fs_base = base;
}

void NativeProcess::install_segment(uint32_t entry, uint64_t base)
{
	if (state->mode != NativeMode::x86 || base > 0xfffff000ULL || base % 4096)
		throw std::runtime_error("native TEB descriptor requires an x86 process and a page-aligned 32-bit address");
	// struct user_desc: entry, base, limit, flags (32-bit segment, data, byte granularity, usable).
	std::vector<uint8_t> descriptor(16);
	const uint32_t fields[] = {entry, uint32_t(base), 0xfff, 0x41};
	for (size_t index = 0; index < 4; ++index)
		for (size_t byte = 0; byte < 4; ++byte)
			descriptor[index * 4 + byte] = uint8_t(fields[index] >> (byte * 8));
	const auto scratch = map_memory(4096, PROT_READ | PROT_WRITE);
	try {
		write_memory(scratch, descriptor);
		const auto result = memory_syscall(SYS_modify_ldt, 1, scratch, descriptor.size());
		if (result != 0)
			throw std::runtime_error("host rejected the native TEB descriptor");
	} catch (...) {
		if (state->child->pid() != -1)
			unmap_memory(scratch);
		throw;
	}
	unmap_memory(scratch);
}

void NativeProcess::add_api_trap(uint64_t address, uint32_t callee_cleanup)
{
	std::lock_guard memory(state->memory_lock);
	state->require_stopped();
	// Traps are registered by the thousand, mostly next to each other: the page around one is read once for those that follow.
	const auto byte_at = [&](uint64_t at) {
		const uint64_t page = at & ~uint64_t(4095);
		if (page != state->trap_page_address || state->trap_page.empty()) {
			state->trap_page = read_memory(page, state->covers(page, 4096, PROT_EXEC) ? 4096 : size_t(at - page + 1));
			state->trap_page_address = page;
		}
		return at - page < state->trap_page.size() ? state->trap_page[at - page] : read_memory(at, 1)[0];
	};
	if (!state->covers(address, 1, PROT_EXEC) || byte_at(address) != 0xcc)
	{
		char text[96];
		std::snprintf(text, sizeof text, "native API trap must be an executable INT3: %llx", static_cast<unsigned long long>(address));
		throw std::runtime_error(text);
	}
	if (state->mode == NativeMode::x86 && (address >= state->limit() || callee_cleanup % 4))
		throw std::runtime_error("native x86 API trap requires a 32-bit address and dword-aligned cleanup");
	const bool returns = state->mode != NativeMode::x86 && state->covers(address + 1, 1, PROT_EXEC) && byte_at(address + 1) == 0xc3;
	auto hint = state->last_trap == state->api_traps.end() ? state->api_traps.end() : std::next(state->last_trap);
	if (hint != state->api_traps.end() && hint->first == address)
		hint->second = {callee_cleanup, returns};
	else
		hint = state->api_traps.insert_or_assign(hint, address, ApiTrap{callee_cleanup, returns});
	state->last_trap = hint;
}

void NativeProcess::add_api_traps(std::map<uint64_t, ApiTrap> traps)
{
	std::lock_guard memory(state->memory_lock);
	state->require_stopped();
	if (state->api_traps.empty())
		state->api_traps = std::move(traps);
	else
		for (auto &[address, trap] : traps)
			state->api_traps.insert_or_assign(address, trap);
	state->last_trap = state->api_traps.end();
}

void NativeProcess::leave_api_traps()
{
	state->traps_left = true;
}

NativeResult NativeProcess::call(uint64_t address, std::span<const uint64_t> arguments,
	std::chrono::milliseconds timeout)
{
	state->require_stopped();
	if (state->side().active_call)
		throw std::runtime_error("native call is already active");
	return begin_call(address, arguments, state->side().stack_top, timeout);
}

NativeResult NativeProcess::callback(uint64_t address, std::span<const uint64_t> arguments,
	std::chrono::milliseconds timeout)
{
	state->require_stopped();
	if (!state->side().active_call || !state->side().awaiting_api) {
		if (std::getenv("RAVEN_BACKTRACE")) {
			void *frames[40];
			const int count = backtrace(frames, 40);
			backtrace_symbols_fd(frames, count, 2);
		}
		throw std::runtime_error(std::string("native callback requires a pending API call (last API ") + api_in_progress + ")");
	}
	if (state->side().callbacks.size() >= 64)
		throw std::runtime_error(std::string("native callback exceeds initial nesting limit (last API ") + api_in_progress + ")");
	if (waiting.task && state->request_gate && !waiting.answered && arguments.size() <= request_arguments) {
		// The guest waits in the stub of the call that makes the callback: it runs the procedure from there and waits again. What is
		// kept of the call is where its frames go on, for an exception that searches or unwinds past the callback; the nonvolatile
		// registers are those the procedure's frames give back.
		if (!state->covers(address, 1, PROT_EXEC))
			throw std::runtime_error("native entry is outside executable image memory");
		NativeContext origin{};
		origin.registers.rip = waiting.trap + 1;
		origin.registers.rsp = waiting.stack;
		origin.registers.rcx = waiting.words[0];
		origin.registers.rdx = waiting.words[1];
		origin.registers.r8 = waiting.words[2];
		origin.registers.r9 = waiting.words[3];
		origin.registers.gs_base = thread_base();
		origin.registers.cs = 0x33;
		origin.registers.ss = 0x2b;
		origin.registers.eflags = 0x202;
		origin.registers.orig_rax = stub_callback;
		state->side().callbacks.push_back(origin);
		state->side().callback_cleanups.push_back(state->side().pending_cleanup);
		leave_request(waiting.block, waiting.trap - state->served_stub_size, address, arguments);
		while (!outer_calls.empty() && outer_calls.back().depth >= state->side().callbacks.size())
			outer_calls.pop_back();
		outer_calls.push_back({waiting, state->side().callbacks.size()});
		waiting.task = 0;
		requesting = true;
		state->child->set_timeout(timeout);
		state->side().awaiting_api = false;
		state->side().awaiting_syscall = false;
		state->side().debug_print_fault = false;
		return resume(timeout);
	}
	// The procedure called keeps the nonvolatile vector and control registers, as the calling convention requires, and the volatile
	// ones are the API call's to change: the general registers are all that has to come back.
	NativeContext saved{};
	trace(PTRACE_GETREGS, state->child->pid(), &saved.registers);
	state->side().callbacks.push_back(saved);
	// A nested API trap overwrites the pending stdcall cleanup of the call that was interrupted.
	state->side().callback_cleanups.push_back(state->side().pending_cleanup);
	try {
		return begin_call(address, arguments, saved.registers.rsp & ~uint64_t(15), timeout);
	} catch (...) {
		if (state->side().stopped && state->child->pid() != -1) {
			try {
				set_context(saved);
			} catch (...) {
				state->child->stop();
				throw;
			}
			state->side().callbacks.pop_back();
			state->side().pending_cleanup = state->side().callback_cleanups.back();
			state->side().callback_cleanups.pop_back();
			state->side().awaiting_api = true;
		} else {
			state->child->stop();
		}
		throw;
	}
}

NativeResult NativeProcess::begin_call(uint64_t address, std::span<const uint64_t> arguments,
	uint64_t stack_ceiling, std::chrono::milliseconds timeout)
{
	if (arguments.size() > 128)
		throw std::runtime_error("native call exceeds initial argument limit");
	if (!state->covers(address, 1, PROT_EXEC))
		throw std::runtime_error("native entry is outside executable image memory");
	state->child->set_timeout(timeout);
	if (state->mode == NativeMode::x86)
		return begin_x86_call(address, arguments, stack_ceiling, timeout);
	const size_t extra = arguments.size() > 4 ? (arguments.size() - 4) * 8 : 0;
	const size_t frame_size = ((32 + extra + 15) & ~size_t(15)) + 8;
	if (stack_ceiling < frame_size)
		throw std::runtime_error("native call stack address underflows");
	const uint64_t rsp = stack_ceiling - frame_size;
	std::vector<uint8_t> frame(frame_size);
	const auto put = [&](size_t offset, uint64_t value) {
		for (size_t byte = 0; byte < 8; ++byte)
			frame[offset + byte] = static_cast<uint8_t>(value >> (byte * 8));
	};
	put(0, state->child->gate);
	for (size_t index = 4; index < arguments.size(); ++index)
		put(40 + (index - 4) * 8, arguments[index]);
	write_memory(rsp, frame);
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	registers.rax = 0;
	registers.rcx = arguments.size() > 0 ? arguments[0] : 0;
	registers.rdx = arguments.size() > 1 ? arguments[1] : 0;
	registers.r8 = arguments.size() > 2 ? arguments[2] : 0;
	registers.r9 = arguments.size() > 3 ? arguments[3] : 0;
	registers.orig_rax = uint64_t(-1);
	registers.eflags = 0x202;
	registers.rip = address;
	registers.rsp = rsp;
	trace(PTRACE_SETREGS, state->child->pid(), &registers);
	state->side().active_call = true;
	state->side().awaiting_api = false;
	state->side().awaiting_syscall = false;
	state->side().debug_print_fault = false;
	return resume(timeout);
}

NativeResult NativeProcess::begin_x86_call(uint64_t address, std::span<const uint64_t> arguments,
	uint64_t stack_ceiling, std::chrono::milliseconds timeout)
{
	// A negative 32-bit value the handlers widened, such as a pseudo handle or a message's -1, goes back as its low half.
	const auto fits = [](uint64_t value) { return value <= UINT32_MAX || (int64_t(value) < 0 && int64_t(value) >= INT32_MIN); };
	if (!std::all_of(arguments.begin(), arguments.end(), fits))
		throw std::runtime_error("native x86 call argument exceeds 32 bits");
	const uint64_t size = arguments.size() * 4;
	if (stack_ceiling > state->limit() || stack_ceiling < size + 16)
		throw std::runtime_error("native call stack address is invalid");
	// Win32 entry points see ESP+4 on a 16-byte boundary so compiler-aligned locals stay aligned.
	const uint64_t first_argument = (stack_ceiling - size) & ~uint64_t(15);
	const uint64_t esp = first_argument - 4;
	std::vector<uint8_t> frame(4 + size);
	const auto put = [&](size_t offset, uint64_t value) {
		for (size_t byte = 0; byte < 4; ++byte)
			frame[offset + byte] = static_cast<uint8_t>(value >> (byte * 8));
	};
	put(0, state->return_gate);
	for (size_t index = 0; index < arguments.size(); ++index)
		put(4 + index * 4, arguments[index]);
	write_memory(esp, frame);
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	registers.rax = registers.rcx = registers.rdx = 0;
	registers.orig_rax = uint64_t(-1);
	registers.eflags = 0x202;
	registers.rip = address;
	registers.rsp = esp;
	registers.cs = 0x23;
	registers.ss = registers.ds = registers.es = 0x2b;
	// The host reloads FS bases from thread state on every switch-in, so the selector and the descriptor base must agree.
	registers.fs = state->side().fs_selector;
	registers.fs_base = state->side().fs_base;
	registers.gs = 0;
	registers.gs_base = 0;
	trace(PTRACE_SETREGS, state->child->pid(), &registers);
	state->side().active_call = true;
	state->side().awaiting_api = false;
	state->side().awaiting_syscall = false;
	state->side().debug_print_fault = false;
	return resume(timeout);
}

NativeResult NativeProcess::resume(std::chrono::milliseconds timeout)
{
	// A process that had already ended is refused as any stopped one is; only a resume under way when another thread ended it takes
	// that thread's result.
	bool ended_before = false;
	{
		std::lock_guard lock(state->ended_lock);
		ended_before = state->ended.has_value();
	}
	try {
		return resume_task(timeout);
	} catch (const std::runtime_error &) {
		// Another host thread ended the process while this one waited for its task, which is gone: the run ends as that thread said.
		std::lock_guard lock(state->ended_lock);
		if (!ended_before && state->ended)
			return *state->ended;
		throw;
	}
}

NativeResult NativeProcess::resume_task(std::chrono::milliseconds timeout)
{
	state->require_stopped();
	if (!state->side().active_call || state->side().awaiting_api) {
		if (std::getenv("RAVEN_BACKTRACE")) {
			void *frames[40];
			const int count = backtrace(frames, 40);
			backtrace_symbols_fd(frames, count, 2);
		}
		throw std::runtime_error(std::string("native process has no resumable call or awaits an API response (last API ") + api_in_progress + ")");
	}
	auto &child = *state->child;
	drain_queued_calls(true);
	child.set_timeout(timeout);
	const auto execution_deadline = std::chrono::steady_clock::now() + timeout;
	int status;
	user_regs_struct registers{};
	int signal;
	std::optional<siginfo_t> event_info;
	// A call answered in the guest's block is given up there: the guest, which did not stop for it, takes the answer and goes on.
	bool runs = false;
	if (waiting.task) {
		if (state->resume_hook)
			state->resume_hook();
		const WaitingCall call = waiting;
		agent::note(call.task, "answer", call.held);
		waiting.task = 0;
		call.block[11] = 0;
		CallCycles::instance().answered(call.block, call.trap - state->served_stub_size, call.seen);
		__atomic_store_n(&call.block[0], uint64_t(0), __ATOMIC_RELEASE);
		if (call.held && agent::request(state->guest_resume(), call.task, nullptr, nullptr) == -1)
			throw std::runtime_error("cannot resume a native guest task after its call");
		forget_registers();
		state->side().stopped = false;
		++state->call_answers;
		runs = true;
	} else if (requesting) {
		// The guest goes from its stub to the procedure asked of it.
		requesting = false;
		if (state->resume_hook)
			state->resume_hook();
		WaitingCall &call = outer_calls.back().call;
		__atomic_store_n(&call.block[0], uint64_t(0), __ATOMIC_RELEASE);
		if (call.held && agent::request(state->guest_resume(), call.task, nullptr, nullptr) == -1)
			throw std::runtime_error("cannot resume a native guest task for its callback");
		call.held = false;
		forget_registers();
		state->side().stopped = false;
		runs = true;
	}
	// A stub that stopped at its breakpoint after its call was answered only has to go on. RAVEN_PROFILE counts the times the turn was
	// taken for that, which a host thread answering beside the turn spares (see serve_stopped_alone).
	const auto answered_stop = [](const uint64_t *block) {
		if (block && !__atomic_load_n(&block[0], __ATOMIC_ACQUIRE) && RuntimeProfile::instance().enabled())
			RuntimeProfile::instance().api("(turn) resume after an answer", std::chrono::nanoseconds(0));
	};
	// The procedure a guest ran inside a stub returned: the call that asked for it is the one in progress again.
	const auto returned = [&](uint64_t *block, uint64_t marker, bool held) {
		while (!outer_calls.empty() && outer_calls.back().depth > state->side().callbacks.size())
			outer_calls.pop_back();
		if (outer_calls.empty() || outer_calls.back().depth != state->side().callbacks.size() || outer_calls.back().call.block != block ||
			outer_calls.back().call.trap != marker - 1 + state->served_stub_size)
			throw std::runtime_error("a native callback returned to no call of the runtime");
		waiting = outer_calls.back().call;
		outer_calls.pop_back();
		waiting.held = held;
		waiting.ran = true;
		state->side().callbacks.pop_back();
		state->side().pending_cleanup = state->side().callback_cleanups.back();
		state->side().callback_cleanups.pop_back();
		state->side().awaiting_api = true;
		state->side().awaiting_syscall = false;
		return NativeResult{NativeStop::returned, block[request_slot + 1], state->child->gate + 1, SIGTRAP};
	};
	for (;;) {
		// SYSEMU blocks host syscall dispatch; invalid syscall gates can fault first. Diagnostics may single-step instead.
		const bool slicing = !parallel() && state->slice.count() > 0 && state->slice_yield && state->slice_wanted && state->slice_wanted();
		// A guest that keeps calling the runtime never has a quiet slice, so the time it has had the processor is checked at every resumption too.
		// A thread inside a served stub keeps the processor until it leaves it: the block it uses is shared by every thread.
		std::chrono::steady_clock::duration period = state->slice;
		if (slicing && std::chrono::steady_clock::now() - state->slice_started >= state->slice) {
			if (inside_served_stub()) {
				++state->slice_deferrals;
				period = std::chrono::microseconds(100);
			} else {
				++state->slice_yield_requests;
				state->slice_yield();
				state->slice_started = std::chrono::steady_clock::now();
			}
		}
		// Sampling interrupts the guest on its own, shorter period; a thread change still waits for the whole slice.
		const bool sampling = state->sample_period.count() > 0 && state->sampler;
		if (slicing || sampling)
			child.set_slice(slicing && sampling ? std::min<std::chrono::steady_clock::duration>(period, state->sample_period) : slicing ? period :
				state->sample_period);
		else
			child.clear_slice();
		event_info.reset();
		// The runtime's own short waits, and other threads run while this one yielded, leave the child a deadline of theirs: this call's
		// comes back before each wait, or a thread that computes long after another ended would be stopped as if its time had run out.
		child.set_deadline(execution_deadline);
		if (runs) {
			runs = false;
		} else {
			if (state->resume_hook)
				state->resume_hook();
			if (uint64_t *const stamps = std::exchange(state->side().service_stamps, nullptr)) {
				CallCycles::instance().answered(stamps, state->side().service_number, state->side().service_seen);
				if (uint64_t *const served = std::exchange(state->side().service_block, nullptr);
					served && state->service_landing && state->mode == NativeMode::x64) {
					user_regs_struct registers{};
					trace(PTRACE_GETREGS, child.pid(), &registers);
					land(served, state->service_landing, state->side().service_number, registers.rip);
					trace(PTRACE_SETREGS, child.pid(), &registers);
				}
			}
			trace(state->steps_left ? PTRACE_SINGLESTEP : state->seccomp ? PTRACE_CONT : PTRACE_SYSEMU, child.pid());
		}
		state->side().stopped = false;
		bool sampled_stop = false;
		if (parallel() && state->execution_park) {
			// The host thread lets the others serve their calls while this guest runs, and waits for the guest's stop by itself.
			const auto until = sampling ? std::min(execution_deadline, std::chrono::steady_clock::now() + state->sample_period) : execution_deadline;
			uint64_t *const block = state->side().served_block;
			status = state->execution_park(child.pid(), until, block);
			forget_registers();
			agent::note(child.pid(), "parked", (long(status) << 8) | (held_in_stub ? 1 : 0) | (block && block[0] ? 2 : 0));
			if (status == -4) {
				// The guest left a call in its block and waits for the answer without having stopped.
				const uint64_t stub = __atomic_load_n(&block[0], __ATOMIC_ACQUIRE);
				draw_left(block, false);
				if (!stub) {
					runs = true;
					continue;
				}
				if (stub & 1)
					return returned(block, stub, std::exchange(held_in_stub, false));
				if (!held_in_stub && serve_alone(block)) {
					runs = true;
					continue;
				}
				if (!std::binary_search(state->call_stubs.begin(), state->call_stubs.end(), stub)) {
					serve_pending();
					if (std::exchange(held_in_stub, false) && agent::request(state->guest_resume(), child.pid(), nullptr, nullptr) == -1)
						throw std::runtime_error("cannot resume a native guest task after its served call");
					runs = true;
					continue;
				}
				const uint64_t seen = CallCycles::instance().seen(block, stub);
				drain_queued_calls(true);
				waiting = WaitingCall{this, child.pid(), block, stub + state->served_stub_size, block[5], {block[1], block[2], block[3], block[4]},
					{block[6], block[7], block[8], block[9]}, false, std::exchange(held_in_stub, false), false, seen};
				state->side().awaiting_api = true;
				state->side().awaiting_syscall = false;
				state->side().debug_print_fault = false;
				state->side().pending_cleanup = 0;
				return {NativeStop::api, waiting.trap, waiting.trap + 1, SIGTRAP};
			}
			// The sampler looks at where the guest is at each period: it is stopped there, then goes on.
			if (status == -1 && sampling && std::chrono::steady_clock::now() < execution_deadline) {
				status = pause_own_task(child.pid());
				sampled_stop = true;
			}
		} else if (parallel() && state->execution_wait) {
			const pid_t task = child.pid();
			bool observed = false;
			uint64_t *const block = state->side().served_block;
			const auto command = [block] { return block && __atomic_load_n(&block[0], __ATOMIC_ACQUIRE); };
			const auto ready = [&] { return command() || queued_pending() || observed || (observed = child.take_stop(task, status)); };
			const auto until = sampling ? std::min(execution_deadline, std::chrono::steady_clock::now() + state->sample_period) : execution_deadline;
			// Other threads that stopped for the runtime are served before this one is looked at again, as a thread that calls the runtime
			// every few microseconds would otherwise be found stopped again at each look and keep the runtime to itself while the calls of
			// the others waited for seconds.
			if (state->execution_turn && child.stops_queued())
				state->execution_turn(ready);
			while (!observed && std::chrono::steady_clock::now() < until) {
				// A fixed count parks too early when an empty event probe avoids the mutex; leave a short window for a guest reply.
				const auto spin_until = std::min(until, std::chrono::steady_clock::now() + std::chrono::microseconds(5));
				// The clock is read every few probes: reading it at each one was the costliest part of the spin. The pause keeps the probes
				// from taking the lines the guest is writing its request to.
				for (unsigned spins = 1; !ready() && (spins++ % 4 || std::chrono::steady_clock::now() < spin_until);)
					__builtin_ia32_pause();
				if (!ready())
					state->execution_wait(ready, until);
				if (command() || queued_pending())
					serve_pending();
			}
			if (!observed) {
				if (sampling && std::chrono::steady_clock::now() < execution_deadline) {
					child.pause_task();
					settle_window(child.pid());
					child.set_timeout(std::chrono::seconds(2));
					status = child.wait();
					sampled_stop = true;
				} else {
					status = -1;
				}
			}
			forget_registers();
		} else {
			status = child.wait(state->poll_served ? &state->poll_served : nullptr);
		}
		// The slice belongs to this resume only; a later wait for a memory operation of the runtime must not see it expire.
		child.clear_slice();
		// A guest the kernel holds within an instruction is let finish it: the interrupt would cut the kernel's delay short and the instruction
		// would start over, so a thread spinning on a value that splits a cache line, as the .NET Framework's Interlocked.Read can, never
		// got past it while its slices kept ending. It is waited for a few times, then interrupted all the same.
		for (int held = 0; status == -2 && held < 20 && held_in_kernel(child.pid()); ++held) {
			child.set_slice(std::chrono::milliseconds(15));
			status = child.wait(state->poll_served ? &state->poll_served : nullptr);
			child.clear_slice();
		}
		if (status == -2) {
			++state->slice_interrupts;
			// The guest ran a whole slice without a stop of its own: interrupt it where it is and let another thread have the processor.
			child.clear_slice();
			agent::interrupt(child.pid());
			int interrupted = 0;
			while (agent::wait(child.pid(), &interrupted, 0) == -1 && errno == EINTR) {}
			if (!WIFSTOPPED(interrupted))
				throw std::runtime_error("native guest exited outside the runtime boundary");
			settle_window(child.pid());
			if (WSTOPSIG(interrupted) == SIGSTOP) {
				state->side().stopped = true;
				if (sampling) {
					user_regs_struct where{};
					trace(PTRACE_GETREGS, child.pid(), &where);
					state->sampler(where.rip);
				}
				// Whether another thread wants the processor is asked again: it may have become ready through a served call meanwhile. When
				// none does, this thread starts a new slice, so the next served call does not interrupt it at once.
				const bool wanted = state->slice.count() > 0 && state->slice_yield && state->slice_wanted && state->slice_wanted();
				if (wanted && std::chrono::steady_clock::now() - state->slice_started >= state->slice && !inside_served_stub()) {
					++state->slice_yield_requests;
					state->slice_yield();
					state->slice_started = std::chrono::steady_clock::now();
				} else if (!wanted) {
					state->slice_started = std::chrono::steady_clock::now();
				}
				continue;
			}
			// A stop of the guest's own came first and the interrupt is still pending. Keep what describes that stop, then let the
			// pending signal be delivered: it arrives before the guest runs another instruction, and a resume without a signal drops it.
			siginfo_t kept{};
			trace(PTRACE_GETSIGINFO, child.pid(), &kept);
			event_info = kept;
			status = interrupted;
			forget_registers();
			agent::request(state->seccomp ? PTRACE_CONT : PTRACE_SYSEMU, child.pid(), nullptr, nullptr);
			int drained = 0;
			while (agent::wait(child.pid(), &drained, 0) == -1 && errno == EINTR) {}
			if (!WIFSTOPPED(drained) || WSTOPSIG(drained) != SIGSTOP)
				throw std::runtime_error("native guest did not stop for the pending interrupt");
		}
		if (status == -1) {
			{
				std::lock_guard lock(state->ended_lock);
				if (!state->ended)
					state->ended = NativeResult{NativeStop::timeout, 0, 0, 0};
			}
			if (std::getenv("RAVEN_TRACE_API")) {
				user_regs_struct where{};
				if (parallel()) {
					child.pause_task();
				} else {
					agent::interrupt(child.pid());
					int ignored = 0;
					while (agent::wait(child.pid(), &ignored, 0) == -1 && errno == EINTR) {}
				}
				if (agent::request(PTRACE_GETREGS, child.pid(), 0, &where) == 0) {
					std::cerr << "raven: guest timeout at rip=0x" << std::hex << where.rip << " rsp=0x" << where.rsp << std::dec << '\n';
					// Where the instruction is: the mapping that holds it, which names an image's file or is anonymous, as a stub is.
					std::ifstream maps("/proc/" + std::to_string(child.pid()) + "/maps");
					for (std::string line; std::getline(maps, line);) {
						unsigned long long low = 0, high = 0;
						if (std::sscanf(line.c_str(), "%llx-%llx", &low, &high) == 2 && where.rip >= low && where.rip < high)
							std::cerr << "raven: guest timeout in " << line << '\n';
					}
				}
			}
			child.stop();
			return {NativeStop::timeout, 0, 0, 0};
		}
		if (!WIFSTOPPED(status))
			throw std::runtime_error("native guest exited outside the runtime boundary");
		state->side().stopped = true;
		drain_queued_calls(true);
		if (parallel())
			draw_left(state->side().served_block, false);
		trace(PTRACE_GETREGS, child.pid(), &registers);
		signal = WSTOPSIG(status);
		if (parallel() && signal == SIGSTOP) {
			if (sampled_stop && state->sampler)
				state->sampler(registers.rip);
			continue;
		}
		if (state->seccomp && signal == SIGTRAP && (status >> 16) == PTRACE_EVENT_SECCOMP)
			signal = SIGTRAP | 0x80;
		// A stub that waited too long for the host thread stops on its own breakpoint. A call still in the block is taken there, the task
		// held in its stub; one answered meanwhile has nothing left to wait for.
		if (signal == SIGTRAP && registers.rip - 1 >= state->served_wait_offset && std::binary_search(state->call_stubs.begin(),
				state->call_stubs.end(), registers.rip - 1 - state->served_wait_offset)) {
			const uint64_t stub = registers.rip - 1 - state->served_wait_offset;
			uint64_t *const block = state->side().served_block;
			if (block && __atomic_load_n(&block[0], __ATOMIC_ACQUIRE) == stub + 1 && !outer_calls.empty())
				return returned(block, stub + 1, true);
			if (!block || __atomic_load_n(&block[0], __ATOMIC_ACQUIRE) != stub) {
				answered_stop(block);
				continue;
			}
			++state->call_waits;
			const uint64_t seen = CallCycles::instance().seen(block, stub);
			waiting = WaitingCall{this, child.pid(), block, stub + state->served_stub_size, block[5], {block[1], block[2], block[3], block[4]},
				{block[6], block[7], block[8], block[9]}, false, true, false, seen};
			state->side().awaiting_api = true;
			state->side().awaiting_syscall = false;
			state->side().debug_print_fault = false;
			state->side().pending_cleanup = 0;
			return {NativeStop::api, waiting.trap, waiting.trap + 1, SIGTRAP};
		}
		// A served stub that waited too long stops on its own breakpoint: its call is answered and it goes on where it stopped.
		if (signal == SIGTRAP && served_wait_trap(registers.rip - 1)) {
			++state->served_waits;
			answered_stop(state->side().served_block);
			serve_pending();
			continue;
		}
		if (signal == SIGTRAP && std::binary_search(state->served_yield_traps.begin(), state->served_yield_traps.end(), registers.rip - 1)) {
			++state->served_yields;
			state->served_block[11] = 0;
			if (state->slice.count() > 0 && state->slice_yield && state->slice_wanted && state->slice_wanted()) {
				++state->slice_yield_requests;
				state->slice_yield();
			}
			state->slice_started = std::chrono::steady_clock::now();
			continue;
		}
		if (state->steps_left && signal == SIGTRAP) {
			siginfo_t step{};
			trace(PTRACE_GETSIGINFO, child.pid(), &step);
			if (step.si_code == TRAP_TRACE || step.si_code == 0) {
				if (state->step_sink)
					state->step_sink(registers.rip);
				--state->steps_left;
				continue;
			}
		}
		break;
	}
	if (signal == (SIGTRAP | 0x80)) {
		state->side().awaiting_syscall = true;
		if (auto &cycles = CallCycles::instance(); cycles.enabled())
			if (uint64_t *const block = agent::block_of(child.pid())) {
				auto &side = state->side();
				side.service_stamps = block + agent::cycle_stamps;
				side.service_number = registers.orig_rax;
				side.service_block = state->served_block_of(registers.gs_base);
				cycles.signalled(side.service_block, side.service_stamps, side.service_number);
				side.service_seen = cycles.seen(side.service_stamps, side.service_number);
			}
		return {NativeStop::syscall, registers.orig_rax, registers.rip, signal};
	}
	state->side().awaiting_syscall = false;
	siginfo_t info{};
	const bool x86 = state->mode == NativeMode::x86;
	// A trap right after the gate or an API breakpoint is that breakpoint: the stop reason is known without asking for it.
	if (event_info)
		info = *event_info;
	else if (signal == SIGTRAP && (registers.rip == (x86 ? state->return_gate : child.gate) + 1 || state->api_traps.contains(registers.rip - 1)))
		info.si_code = SI_KERNEL;
	else
		trace(PTRACE_GETSIGINFO, child.pid(), &info);
	state->side().debug_print_fault=signal==SIGSEGV && info.si_code==SI_KERNEL && registers.rax==1;
	if (signal == SIGTRAP && info.si_code == TRAP_HWBKPT) {
		// Reading the stop reason is enough; DR6 must be cleared or the next trap reports a stale cause.
		agent::request(PTRACE_POKEUSER, child.pid(), reinterpret_cast<void *>(offsetof(struct user, u_debugreg) + 6 * sizeof(unsigned long)), nullptr);
	}
	const bool breakpoint = signal == SIGTRAP && (info.si_code == TRAP_BRKPT || info.si_code == SI_KERNEL);
	if (breakpoint && registers.rip == (x86 ? state->return_gate : child.gate) + 1) {
		if (state->side().callbacks.empty()) {
			state->side().active_call = false;
		} else {
			try {
				set_context(state->side().callbacks.back());
			} catch (...) {
				child.stop();
				throw;
			}
			state->side().callbacks.pop_back();
			state->side().pending_cleanup = state->side().callback_cleanups.back();
			state->side().callback_cleanups.pop_back();
			state->side().awaiting_api = true;
		}
		return {NativeStop::returned, x86 ? registers.rax & 0xffffffff : registers.rax, registers.rip, signal};
	}
	if (breakpoint) {
		std::unique_lock memory(state->memory_lock);
		if (const auto trap = state->api_traps.find(registers.rip - 1); trap != state->api_traps.end()) {
			state->side().pending_cleanup = trap->second.cleanup;
			memory.unlock();
			state->side().awaiting_api = true;
			return {NativeStop::api, registers.rip - 1, registers.rip, signal};
		}
	}
	const uint64_t fault_address = signal == SIGSEGV || signal == SIGBUS || signal == SIGILL || signal == SIGFPE ?
		reinterpret_cast<uint64_t>(info.si_addr) : 0;
	NativeResult stopped{NativeStop::fault, registers.rax, registers.rip, signal, fault_address, info.si_code};
	// Guest memory up to `size` bytes, or up to the end of the page where the next one cannot be read.
	const auto read = [this](uint64_t address, size_t size) {
		for (const size_t count : {size, std::min<size_t>(size, 4096 - address % 4096)})
			try {
				return read_memory(address, count);
			} catch (const std::runtime_error &) {
			}
		return std::vector<uint8_t>();
	};
	stopped.fault = linux_processor_fault({signal, info, registers, !x86, agent::processor_trap(child.pid()), read, [this] { return context().xstate; }});
	return stopped;
}

void NativeProcess::set_api_argument(size_t index, uint32_t value)
{
	if (probing)
		throw ApiProbed{};
	state->require_stopped();
	if (!state->side().awaiting_api || state->mode != NativeMode::x86 || index > 127)
		throw std::runtime_error("native argument rewrite requires a pending x86 API call");
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	const uint8_t bytes[4] = {uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)};
	write_memory(registers.rsp + 4 + index * 4, bytes);
}

void NativeProcess::restart_slice()
{
	state->slice_started = std::chrono::steady_clock::now();
}

void NativeProcess::set_time_slicing(std::chrono::milliseconds slice, std::function<bool()> wanted, std::function<void()> yield)
{
	state->slice = slice;
	state->slice_wanted = std::move(wanted);
	state->slice_yield = std::move(yield);
}

void NativeProcess::set_guest_sampler(std::chrono::milliseconds period, std::function<void(uint64_t)> sampler)
{
	state->sample_period = period;
	state->sampler = std::move(sampler);
}

void NativeProcess::place_served_block(uint64_t teb, uint64_t guest)
{
	// Raven's extended TEB holds this thread's command block beyond the Windows fields.
	write_memory(teb + 0x1ff0, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&guest), 8));
}

void NativeProcess::make_served_block(uint64_t teb, uint64_t &guest, uint64_t *&host)
{
	std::lock_guard memory(state->memory_lock);
	guest = map_shared_memory(state->mode == NativeMode::x64 ? DrawingQueue::block_size : 4096, PROT_READ | PROT_WRITE);
	place_served_block(teb, guest);
	host = static_cast<uint64_t *>(state->shared_views.at(guest)->host);
	state->served_owners.emplace(host, teb);
	host[request_routine] = state->request_gate;
	if (state->drawing)
		host[DrawingQueue::present] = host[DrawingQueue::enabled] = 1;
	if (state->mode == NativeMode::x64 && std::getenv("RAVEN_QUEUED_GRAPHICS")) {
		host[ServedQueue::enabled] = 1;
		state->queued_blocks.emplace_back(guest, host);
	}
}

uint64_t NativeProcess::serving_teb() const
{
	std::lock_guard memory(state->memory_lock);
	if (!state->side().serving) return 0;
	if (!parallel()) return state->side().teb;
	const auto found = state->served_owners.find(state->side().served_block);
	if (found == state->served_owners.end()) throw std::runtime_error("served call has no thread-block owner");
	return found->second;
}

bool NativeProcess::serving() const
{
	return state->side().serving;
}

void NativeProcess::decline_served()
{
	if (!state->side().serving || state->side().serving_queued)
		throw std::runtime_error("only a synchronous served call can be declined");
	state->served_declined = true;
}

bool NativeProcess::serving_queued() const
{
	return state->side().serving && state->side().serving_queued;
}

void NativeProcess::set_thread_listings(uint64_t table)
{
	if (parallel() && state->side().served_block)
		__atomic_store_n(&state->side().served_block[served_stub::listings], table, __ATOMIC_RELEASE);
}

void NativeProcess::set_queued_gl_elements(bool available)
{
	if (parallel() && state->side().served_block)
		__atomic_store_n(&state->side().served_block[ServedQueue::gl_elements], uint64_t(available), __ATOMIC_RELEASE);
}

void NativeProcess::set_served_calls(uint64_t *block, std::vector<uint64_t> stubs, size_t stub_size, size_t wait_offset,
	std::vector<uint64_t> yield_traps, std::function<void(uint64_t)> handler, std::vector<uint64_t> queued_stubs)
{
	std::sort(stubs.begin(), stubs.end());
	std::sort(yield_traps.begin(), yield_traps.end());
	std::sort(queued_stubs.begin(), queued_stubs.end());
	state->queued_stubs = std::move(queued_stubs);
	state->served_wait_offset = wait_offset;
	state->served_block = block;
	state->served_stubs = std::move(stubs);
	state->served_yield_traps = std::move(yield_traps);
	state->served_stub_size = stub_size;
	state->served_handler = std::move(handler);
	if (parallel() && state->served_handler && !state->side().served_block)
		make_served_block(state->mode == NativeMode::x86 ? state->side().fs_base : context().registers.gs_base, state->side().served_guest,
			state->side().served_block);
	state->poll_served = [this] {
		if (!serve_pending())
			return false;
		// A served call can make another thread ready (a wake) without the guest stopping, so the guest gets a slice to be measured
		// against if it has none.
		// Give the acknowledged stub time to reach its own safe breakpoint before forcing a signal stop.
		const auto *block = parallel() ? state->side().served_block : state->served_block;
		if (block[11])
			state->child->set_slice(state->slice);
		else if (state->slice.count() > 0 && state->slice_yield)
			state->child->ensure_slice(state->slice_started + state->slice);
		return true;
	};
}

void NativeProcess::set_served_calls32(std::vector<uint64_t> stubs, std::vector<uint64_t> shared,
	std::function<void(uint64_t)> handler)
{
	if (state->mode != NativeMode::x86)
		throw std::runtime_error("32-bit served calls need a 32-bit process");
	std::sort(shared.begin(), shared.end());
	state->served_shared32 = std::move(shared);
	uint64_t *block = nullptr;
	if (!parallel()) {
		make_served_block(state->side().fs_base, state->served_guest32, block);
		state->child->bell = block + served_stub::bell;
	}
	set_served_calls(block, std::move(stubs), served_stub::size32, served_stub::size32, {}, std::move(handler));
}

void NativeProcess::set_call_stubs(std::vector<uint64_t> stubs)
{
	if (!std::is_sorted(stubs.begin(), stubs.end()))
		std::sort(stubs.begin(), stubs.end());
	state->call_stubs = std::move(stubs);
}

std::array<uint64_t, 3> NativeProcess::call_counts() const
{
	return {state->call_answers, state->call_waits, state->call_settles};
}

bool NativeProcess::served_wait_trap(uint64_t address) const
{
	if (state->mode == NativeMode::x86)
		return std::binary_search(state->served_shared32.begin(), state->served_shared32.end(), address - served_stub::calls32_wait());
	const auto after = std::upper_bound(state->served_stubs.begin(), state->served_stubs.end(), address);
	return after != state->served_stubs.begin() && address - *(after - 1) == state->served_wait_offset;
}

bool NativeProcess::inside_served_stub() const
{
	if (state->served_stubs.empty())
		return false;
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	if (std::binary_search(state->served_yield_traps.begin(), state->served_yield_traps.end(), registers.rip - 1))
		return false;
	const auto shared = std::upper_bound(state->served_shared32.begin(), state->served_shared32.end(), registers.rip);
	if (shared != state->served_shared32.begin() && registers.rip - *(shared - 1) < served_stub::calls32().size())
		return true;
	const auto after = std::upper_bound(state->served_stubs.begin(), state->served_stubs.end(), registers.rip);
	return after != state->served_stubs.begin() && registers.rip - *(after - 1) < state->served_stub_size;
}

uint64_t NativeProcess::serve_call(uint64_t stub, std::vector<uint64_t> words, std::array<uint64_t, 4> floats, uint64_t stack, bool queued)
{
	++state->served_calls;
	return translated_call(std::move(words), floats, stack, queued, [&] { state->served_handler(stub); });
}

uint64_t NativeProcess::serve_beside(std::vector<uint64_t> words, std::array<uint64_t, 4> floats, uint64_t stack, const std::function<void()> &handler,
	bool queued)
{
	return translated_call(std::move(words), floats, stack, queued, handler);
}

uint64_t NativeProcess::translated_call(std::vector<uint64_t> words, std::array<uint64_t, 4> floats, uint64_t stack, bool queued,
	const std::function<void()> &handler)
{
	auto translated_words = std::move(state->side().translated_words);
	const auto translated_depth = state->side().translated_depth;
	const auto translated_floats = state->side().translated_floats;
	const auto translated_result = state->side().translated_result;
	state->side().translated_words.reset();
	const bool was_serving = state->side().serving;
	const bool was_queued = state->side().serving_queued;
	const uint64_t was_stack = state->side().served_stack;
	state->side().serving = true;
	state->side().serving_queued = queued;
	state->side().served_stack = stack;
	const auto restore = [&] {
		state->side().translated_words = std::move(translated_words);
		state->side().translated_depth = translated_depth;
		state->side().translated_floats = translated_floats;
		state->side().translated_result = translated_result;
		state->side().serving = was_serving;
		state->side().serving_queued = was_queued;
		state->side().served_stack = was_stack;
	};
	uint64_t result = 0;
	try {
		begin_translated_call(std::move(words), floats);
		handler();
		result = end_translated_call();
	} catch (...) {
		state->side().translated_words.reset();
		restore();
		throw;
	}
	restore();
	return result;
}

bool NativeProcess::queued_pending() const
{
	const auto *block = parallel() ? state->side().served_block : nullptr;
	return block && __atomic_load_n(&block[ServedQueue::head], __ATOMIC_ACQUIRE) != block[ServedQueue::tail];
}

namespace {

// Holds a ring's `draining` word, so that its records are served once and in order.
class QueueClaim {
public:
	explicit QueueClaim(uint64_t *block) : word(block + ServedQueue::draining)
	{
		for (uint64_t free = 0; !__atomic_compare_exchange_n(word, &free, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED); free = 0)
			sched_yield();
	}
	~QueueClaim() { __atomic_store_n(word, 0, __ATOMIC_RELEASE); }
	QueueClaim(const QueueClaim &) = delete;
	QueueClaim &operator=(const QueueClaim &) = delete;

private:
	uint64_t *word;
};

}

bool NativeProcess::drain_queued_alone(uint64_t *block)
{
	if (__atomic_load_n(&block[ServedQueue::head], __ATOMIC_ACQUIRE) == __atomic_load_n(&block[ServedQueue::tail], __ATOMIC_ACQUIRE))
		return true;
	if (!state->concurrent_queued)
		return false;
	QueueClaim claim(block);
	const uint64_t head = __atomic_load_n(&block[ServedQueue::head], __ATOMIC_ACQUIRE);
	uint64_t tail = block[ServedQueue::tail];
	if (head - tail > ServedQueue::capacity)
		return false;
	while (tail != head) {
		const auto *record = block + ServedQueue::records + (tail % ServedQueue::capacity) * ServedQueue::words;
		if (!std::binary_search(state->queued_stubs.begin(), state->queued_stubs.end(), record[0]) ||
			!state->concurrent_queued(record[0], record + 1))
			return false;
		CallCycles::instance().queued(record[0]);
		__atomic_fetch_add(&state->queued_calls, 1, __ATOMIC_RELAXED);
		__atomic_store_n(&block[ServedQueue::tail], ++tail, __ATOMIC_RELEASE);
	}
	return true;
}

bool NativeProcess::drain_queued_calls(bool all)
{
	if (all) {
		// A caller may have observed another thread's atomic publication without a Windows wait. The served handler selects each
		// producer's TLS, so flush every thread before a synchronous operation can observe their commands.
		auto *current = state->side().served_block;
		bool drained = false;
		// The handlers may change the guest's memory, so they run on a copy of the list, without the lock.
		const auto blocks = [&] {
			std::lock_guard memory(state->memory_lock);
			return state->queued_blocks;
		}();
		try {
			for (const auto &[guest, block] : blocks) {
				(void)guest;
				if (__atomic_load_n(&block[ServedQueue::head], __ATOMIC_ACQUIRE) == block[ServedQueue::tail])
					continue;
				state->side().served_block = block;
				drained |= drain_queued_calls();
			}
		} catch (...) {
			state->side().served_block = current;
			throw;
		}
		state->side().served_block = current;
		return drained;
	}
	if (!queued_pending())
		return false;
	auto *block = state->side().served_block;
	QueueClaim claim(block);
	const uint64_t head = __atomic_load_n(&block[ServedQueue::head], __ATOMIC_ACQUIRE);
	uint64_t tail = block[ServedQueue::tail];
	if (head - tail > ServedQueue::capacity)
		throw std::runtime_error("native served queue indices exceed capacity");
	// Consume a bounded snapshot. The producer may reuse a slot only after its arguments have been copied and served.
	while (tail != head) {
		const auto *record = block + ServedQueue::records + (tail % ServedQueue::capacity) * ServedQueue::words;
		const uint64_t stub = record[0];
		if (!std::binary_search(state->queued_stubs.begin(), state->queued_stubs.end(), stub))
			throw std::runtime_error("native served queue contains a synchronous or unknown call");
		serve_call(stub, {record[1], record[2], record[3], record[4], record[5], record[6], record[7], record[8]},
			{record[9], record[10], record[11], record[12]}, 0, true);
		CallCycles::instance().queued(stub);
		__atomic_fetch_add(&state->queued_calls, 1, __ATOMIC_RELAXED);
		__atomic_store_n(&block[ServedQueue::tail], ++tail, __ATOMIC_RELEASE);
	}
	return true;
}

bool NativeProcess::serve_pending()
{
	const bool queued = drain_queued_calls();
	uint64_t *block = parallel() ? state->side().served_block : state->served_block;
	if (!block)
		return queued;
	const uint64_t stub = __atomic_load_n(&block[0], __ATOMIC_ACQUIRE);
	if (!stub && !queued)
		return false;
	// A synchronous call observes every earlier queued record on this thread.
	bool declined = false;
	const uint64_t seen = stub ? CallCycles::instance().seen(block, stub) : 0;
	if (stub) {
		drain_queued_calls(true);
		state->served_declined = false;
		if (state->mode == NativeMode::x86) {
			std::array<uint32_t, served_stub::arguments32> words;
			std::memcpy(words.data(), &block[1], sizeof words);
			block[10] = serve_call(stub, {words.begin(), words.end()}, {}, 0);
		} else {
			block[10] = serve_call(stub, {block[1], block[2], block[3], block[4]}, {block[6], block[7], block[8], block[9]}, block[5] + 40);
		}
		declined = std::exchange(state->served_declined, false);
	}
	if (state->resume_hook)
		state->resume_hook();
	// The stub saves its result in RAX before obeying this request; later threads may then overwrite the shared result slot.
	const bool due = state->slice.count() > 0 && state->slice_yield &&
		std::chrono::steady_clock::now() - state->slice_started >= state->slice;
	block[11] = declined ? 2 : !parallel() && !state->served_yield_traps.empty() && due;
	if (stub) {
		CallCycles::instance().answered(block, stub, seen);
		__atomic_store_n(&block[0], 0, __ATOMIC_RELEASE);
	}
	// Parallel threads own their results, so another host frame can run as soon as this reply is published.
	if (parallel() && due) {
		state->slice_started = std::chrono::steady_clock::now();
		if (state->slice_wanted && state->slice_wanted())
			state->slice_yield();
	}
	return true;
}

void NativeProcess::set_resume_hook(std::function<void()> hook)
{
	state->resume_hook = std::move(hook);
}

void NativeProcess::begin_translated_call(std::vector<uint64_t> words, std::array<uint64_t, 4> floats)
{
	auto &side = state->side();
	if (side.translated_words)
		side.outer_translated.push_back({std::move(*side.translated_words), side.translated_depth, side.translated_floats, side.translated_result});
	side.translated_words = std::move(words);
	side.translated_depth = side.callbacks.size();
	side.translated_floats = floats;
	side.translated_result = 0;
}

uint64_t NativeProcess::end_translated_call()
{
	auto &side = state->side();
	const auto result = side.translated_result;
	side.translated_words.reset();
	if (!side.outer_translated.empty()) {
		auto &outer = side.outer_translated.back();
		side.translated_words = std::move(outer.words);
		side.translated_depth = outer.depth;
		side.translated_floats = outer.floats;
		side.translated_result = outer.result;
		side.outer_translated.pop_back();
	}
	return result;
}

std::vector<uint64_t> NativeProcess::api_arguments(size_t count) const
{
	if (probing)
		throw ApiProbed{};
	state->require_stopped();
	if (state->side().translated_words && state->side().callbacks.size() == state->side().translated_depth) {
		auto words = *state->side().translated_words;
		if (state->side().serving && count > words.size() && count <= 128) {
			const auto stack = read_memory(state->side().served_stack, (count - words.size()) * 8);
			for (size_t offset = 0; offset < stack.size(); offset += 8) {
				uint64_t value = 0;
				std::memcpy(&value, stack.data() + offset, 8);
				words.push_back(value);
			}
		}
		words.resize(count);
		return words;
	}
	if (!state->side().awaiting_api || count > 128)
		throw std::runtime_error("native process is not at an API or exceeds argument limit");
	if (waiting.task) {
		// The stub left the register arguments in the block; the others are on the stack it was called with.
		std::vector<uint64_t> arguments(waiting.words.begin(), waiting.words.end());
		arguments.resize(count);
		if (count > 4) {
			if (waiting.stack > UINT64_MAX - 40)
				throw std::runtime_error("native API stack address overflows");
			const auto stack = read_memory(waiting.stack + 40, (count - 4) * 8);
			std::memcpy(arguments.data() + 4, stack.data(), stack.size());
		}
		return arguments;
	}
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	if (state->mode == NativeMode::x86) {
		std::vector<uint64_t> values(count);
		if (!count)
			return values;
		const auto stack = read_memory(registers.rsp + 4, count * 4);
		for (size_t index = 0; index < count; ++index)
			for (size_t byte = 0; byte < 4; ++byte)
				values[index] |= uint64_t(stack[index * 4 + byte]) << (byte * 8);
		return values;
	}
	const uint64_t first[] = {registers.rcx, registers.rdx, registers.r8, registers.r9};
	std::vector<uint64_t> arguments(count);
	for (size_t index = 0; index < std::min(count, size_t(4)); ++index)
		arguments[index] = first[index];
	if (count > 4) {
		if (registers.rsp > UINT64_MAX - 40)
			throw std::runtime_error("native API stack address overflows");
		const auto stack = read_memory(registers.rsp + 40, (count - 4) * 8);
		for (size_t index = 4; index < count; ++index) {
			for (size_t byte = 0; byte < 8; ++byte)
				arguments[index] |= uint64_t(stack[(index - 4) * 8 + byte]) << (byte * 8);
		}
	}
	return arguments;
}

std::array<uint64_t, 4> NativeProcess::api_float_arguments() const
{
	if (probing)
		throw ApiProbed{};
	state->require_stopped();
	if (state->side().translated_words && state->side().callbacks.size() == state->side().translated_depth)
		return state->side().translated_floats;
	if (!state->side().awaiting_api || state->mode != NativeMode::x64)
		throw std::runtime_error("native process is not at an x64 API call");
	if (waiting.task)
		return waiting.floats;
	user_fpregs_struct registers{};
	trace(PTRACE_GETFPREGS, state->child->pid(), &registers);
	std::array<uint64_t, 4> result{};
	for (size_t index = 0; index < 4; ++index)
		std::memcpy(&result[index], reinterpret_cast<const uint8_t *>(registers.xmm_space) + index * 16, 8);
	return result;
}

void NativeProcess::enter_nt_service(uint64_t instruction, uint32_t number)
{
	state->require_stopped();
	if (state->mode != NativeMode::x64)
		throw std::runtime_error("native NT services are x64 only");
	if (!state->side().active_call || state->side().awaiting_api || !state->side().awaiting_syscall)
		throw std::runtime_error("native process is not at a pending syscall service");
	auto saved=context();
	if (saved.registers.rip!=instruction || saved.registers.orig_rax!=number || instruction<2 ||
		!state->covers(instruction-2,3,PROT_EXEC) || read_memory(instruction-2,3)!=std::vector<uint8_t>{0x0f,0x05,0xc3})
		throw std::runtime_error("native NT service boundary does not match the captured syscall");
	// x64 NT service stubs preserve argument one in R10 before SYSCALL replaces RCX.
	saved.registers.rcx=saved.registers.r10;
	saved.registers.orig_rax=uint64_t(-1);
	set_context(saved);
	state->side().awaiting_syscall=false;
	state->side().awaiting_api=true;
}

void NativeProcess::complete_debug_print(uint64_t instruction)
{
	state->require_stopped();
	if (state->mode != NativeMode::x64)
		throw std::runtime_error("native debug print services are x64 only");
	const auto saved=context();
	if (!state->side().active_call || state->side().awaiting_api || state->side().awaiting_syscall || !state->side().debug_print_fault ||
		saved.registers.rip!=instruction || saved.registers.rax!=1 || !state->covers(instruction,4,PROT_EXEC) ||
		read_memory(instruction,4)!=std::vector<uint8_t>{0xcd,0x2d,0xcc,0xc3})
		throw std::runtime_error("native debug print does not match a captured INT 2D service");
	state->side().debug_print_fault=false;
	state->side().awaiting_api=true;
	return_api(0);
}

void NativeProcess::return_api(uint64_t value)
{
	if (probing)
		throw ApiProbed{};
	state->require_stopped();
	if (state->side().translated_words && state->side().callbacks.size() == state->side().translated_depth) {
		state->side().translated_result = value;
		return;
	}
	if (!state->side().awaiting_api)
		throw std::runtime_error("native process is not awaiting an API result");
	if (waiting.task) {
		// The stub takes the answer from the block once the call is given up (see resume).
		waiting.block[10] = value;
		waiting.answered = true;
		state->side().awaiting_api = false;
		return;
	}
	user_regs_struct registers{};
	trace(PTRACE_GETREGS, state->child->pid(), &registers);
	if (state->mode == NativeMode::x86) {
		if (std::getenv("RAVEN_TRACE_X86"))
			std::fprintf(stderr, "  -> %llx\n", static_cast<unsigned long long>(value & 0xffffffffULL));
		const auto stack = read_memory(registers.rsp, 4);
		registers.rip = 0;
		for (size_t byte = 0; byte < 4; ++byte)
			registers.rip |= uint64_t(stack[byte]) << (byte * 8);
		registers.rsp += 4 + state->side().pending_cleanup;
		registers.rax = value & 0xffffffff;
		registers.rdx = value >> 32;
		registers.orig_rax = uint64_t(-1);
		trace(PTRACE_SETREGS, state->child->pid(), &registers);
		state->side().awaiting_api = false;
		return;
	}
	// Stopped right after a breakpoint that a RET follows: the guest returns by itself.
	const bool returns = [&] {
		std::lock_guard memory(state->memory_lock);
		const auto trap = state->api_traps.find(registers.rip - 1);
		return trap != state->api_traps.end() && trap->second.returns;
	}();
	if (returns) {
		registers.rax = value;
		registers.orig_rax = uint64_t(-1);
		trace(PTRACE_SETREGS, state->child->pid(), &registers);
		state->side().awaiting_api = false;
		return;
	}
	if (registers.rsp > UINT64_MAX - 8)
		throw std::runtime_error("native API return stack address overflows");
	const auto stack = read_memory(registers.rsp, 8);
	registers.rip = 0;
	for (size_t byte = 0; byte < 8; ++byte)
		registers.rip |= uint64_t(stack[byte]) << (byte * 8);
	registers.rsp += 8;
	registers.rax = value;
	registers.orig_rax = uint64_t(-1);
	trace(PTRACE_SETREGS, state->child->pid(), &registers);
	state->side().awaiting_api = false;
}

static NativeResult execute(const PEImage &image, LoadedImage &loaded, std::span<LoadedImage *const> images,
	const std::string &bootstrap, std::chrono::milliseconds timeout)
{
	NativeProcess process(images, bootstrap, timeout);
	return process.call(loaded.base() + image.entry, {}, timeout);
}

NativeResult run_native_entry(const PEImage &image, LoadedImage &loaded,
	const std::string &bootstrap, std::chrono::milliseconds timeout)
{
	if (!image.is_64)
		throw std::runtime_error("native PE32 execution is not implemented");
	if ((image.characteristics & 0x2000) != 0 || !image.imports().empty() ||
		image.directories[9].size != 0 || image.directories[13].size != 0 || image.directories[14].size != 0)
		throw std::runtime_error("native entry requires an executable without imports, TLS, delayed imports or CLR initialization");
	LoadedImage *images[] = {&loaded};
	return execute(image, loaded, images, bootstrap, timeout);
}

NativeResult run_native_modules(ModuleSet &modules, PEModule &entry,
	const std::string &bootstrap, std::chrono::milliseconds timeout)
{
	if ((entry.image.characteristics & 0x2000) != 0 ||
		!std::any_of(modules.all().begin(), modules.all().end(), [&](const auto &item) { return item.second.get() == &entry; }))
		throw std::runtime_error("native module entry must be an executable in the supplied graph");
	std::vector<LoadedImage *> images;
	for (const auto &[name, module] : modules.all()) {
		if (!module->image.is_64)
			throw std::runtime_error("native PE32 execution is not implemented");
		if (module->image.directories[9].size || module->image.directories[13].size || module->image.directories[14].size ||
			((module->image.characteristics & 0x2000) != 0 && module->image.entry))
			throw std::runtime_error("native module requires unsupported DLL, TLS, delayed import or CLR initialization: " + name);
		images.push_back(&module->loaded);
	}
	modules.bind_imports();
	return execute(entry.image, entry.loaded, images, bootstrap, timeout);
}

}

#include "native_cpu.h"
#include "cpu/linux_reach.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <thread>

// The guest born with the host's C library: Windows code calls Linux functions in its own process, which load libraries there and make
// their system calls without stopping for the runtime.

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

int main(int argc, char **argv)
{
	try {
		if (argc != 4)
			throw std::runtime_error("bootstrap and test library paths required");
		const std::array<raven::LoadedImage *, 0> images{};
		const auto timeout = std::chrono::seconds(5);
		check(raven::NativeProcess(images, argv[1], timeout).linux_side() == 0, "the guest without a C library handed a Linux side");
		// A task for each guest thread, as the runtime runs them.
		setenv("RAVEN_PARALLEL", "1", 1);
		raven::NativeProcess process(images, argv[2], timeout);
		raven::LinuxReach reach(process);
		check(reach.side().version == RAVEN_LINUX_SIDE_VERSION, "the Linux side has another version");
		std::ifstream status("/proc/" + std::to_string(process.agent_task()) + "/status");
		pid_t guest = 0;
		for (std::string line; std::getline(status, line);)
			if (line.rfind("Tgid:", 0) == 0)
				guest = pid_t(std::stol(line.substr(5)));
		const uint64_t selector = process.dispatch_selector(guest);
		check(selector != 0, "the guest's first task has no selector in the agent's hands");
		// Windows code reaches the Linux side as a DLL does, through code of its own (LinuxReach); the version lands at 0x300 of the
		// records, getcontext's record at 0x400.
		const uint64_t data = reach.records();
		// Each thread keeps its binding in its TEB: the first one's TEB at 0 of the pages, the second's at 0x1000.
		const uint64_t tebs = process.map_memory(8192, PROT_READ | PROT_WRITE);
		auto context = process.context();
		context.registers.gs_base = tebs;
		process.set_context(context);
		const uint64_t first_block = reach.bind_thread(selector);
		check(first_block != 0, "the first thread got no thread block");
		// The C library itself: its getpid makes a system call, which is the guest's own process's.
		const uint64_t getpid = reach.symbol(reach.open("libc.so.6"), "getpid");
		check(getpid != 0 && pid_t(reach.unix_call(getpid, 0)) == guest, "getpid in the guest answered another process");
		// Linux code runs on the thread's own Linux stack, which the TEB names; getcontext records RSP at word 20 of its record.
		uint64_t top = 0, rsp = 0;
		check(reach.unix_call(reach.symbol(0, "getcontext"), data + 0x400) == 0 && process.read_alone(data + 0x400 + 160, &rsp, 8) &&
			process.read_alone(tebs + RAVEN_TEB_LINUX_STACK, &top, 8) && rsp <= top && rsp > top - RAVEN_LINUX_STACK_SIZE,
			"Linux code did not run on the thread's Linux stack");

		// A thread Linux code starts, as a driver's, makes its system calls itself once its maker is back in Windows code, where the
		// system calls are the runtime's.
		const uint64_t late = reach.symbol(reach.open(argv[3]), "raven_start_late_thread");
		check(late != 0 && reach.unix_call(late, data + 0x800) == 1, "Linux code could not start a thread");
		const uint64_t go = 1;
		process.write_memory(data + 0x800, std::span(reinterpret_cast<const uint8_t *>(&go), sizeof go));
		uint64_t answered = 0;
		for (int look = 0; look < 400 && !answered; ++look) {
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
			check(process.read_alone(data + 0x808, &answered, sizeof answered), "the guest is gone");
		}
		check(answered == 64, "a thread Linux code started could not make its system calls once its maker ran Windows code");

		// The Vulkan loader, loaded from disk into the guest, answers there.
		const uint64_t vulkan = reach.open("libvulkan.so.1");
		const uint64_t enumerate = vulkan ? reach.symbol(vulkan, "vkEnumerateInstanceVersion") : 0;
		check(enumerate != 0 && reach.unix_call(enumerate, data + 0x300) == 0, "vkEnumerateInstanceVersion failed in the guest");
		uint32_t version = 0;
		check(process.read_alone(data + 0x300, &version, sizeof version) && (version >> 22) >= 1, "the guest's loader gave no version");

		// Another thread borrows a thread block of its own: its errno lies elsewhere, and its system calls are its own task's.
		const uint64_t errno_location = reach.symbol(0, "__errno_location"), first_errno = reach.unix_call(errno_location, 0);
		const uint64_t stack = process.map_memory(65536, PROT_READ | PROT_WRITE);
		auto other = process.new_thread(stack + 65536, tebs + 4096);
		const auto mine = process.save_thread(false);
		process.load_thread(other);
		const uint64_t other_block = reach.bind_thread(process.dispatch_selector(other.task));
		check(other_block != 0 && other_block != first_block, "the second thread got no thread block of its own");
		const uint64_t other_errno = reach.unix_call(errno_location, 0);
		check(other_errno != 0 && other_errno != first_errno, "the second thread's errno is the first one's");
		// Its own task makes the call; the process is the guest's, which its threads share.
		const uint64_t gettid = reach.symbol(reach.open("libc.so.6"), "gettid");
		check(gettid != 0 && pid_t(reach.unix_call(gettid, 0)) == other.task, "the second thread's system call went to another task");
		const uint64_t hand_over = reach.symbol(reach.open(argv[3]), "raven_hand_over_lock");
		check(hand_over != 0 && reach.unix_call(hand_over, 0) == 1, "the second thread could not release a lock with priority inheritance");
		check(reach.unix_call(enumerate, data + 0x308) == 0, "vkEnumerateInstanceVersion failed in the second thread");
		process.load_thread(mine);
		check(pid_t(reach.unix_call(getpid, 0)) == guest && reach.unix_call(errno_location, 0) == first_errno, "the first thread lost its binding");
		std::cout << "Linux side in the guest: C library and Vulkan loader loaded and called from Windows code, Vulkan " << (version >> 22)
			<< "." << ((version >> 12) & 0x3ff) << '\n';
		return 0;
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}

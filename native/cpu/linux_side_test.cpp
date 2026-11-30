#include "native_cpu.h"
#include "cpu/linux_side.h"

#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sys/mman.h>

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
		if (argc != 3)
			throw std::runtime_error("bootstrap paths required");
		const std::array<raven::LoadedImage *, 0> images{};
		const auto timeout = std::chrono::seconds(5);
		check(raven::NativeProcess(images, argv[1], timeout).linux_side() == 0, "the guest without a C library handed a Linux side");
		raven::NativeProcess process(images, argv[2], timeout);
		raven_linux_side side{};
		// The table lies in the bootstrap's own read-only data, which the runtime did not map.
		check(process.linux_side() && process.read_alone(process.linux_side(), &side, sizeof side), "no Linux side to read");
		check(side.version == RAVEN_LINUX_SIDE_VERSION, "the Linux side has another version");
		std::ifstream status("/proc/" + std::to_string(process.agent_task()) + "/status");
		pid_t guest = 0;
		for (std::string line; std::getline(status, line);)
			if (line.rfind("Tgid:", 0) == 0)
				guest = pid_t(std::stol(line.substr(5)));
		const uint64_t selector = process.dispatch_selector(guest);
		check(selector != 0, "the guest's first task has no selector in the agent's hands");

		// Windows code reaches the Linux side as a DLL does, through code of its own: here a jump to bind_thread at 0 and to unix_call at
		// 0x10 from a page the runtime mapped. The records the calls take lie at 0x100, their names from 0x200, the version at 0x300.
		const uint64_t page = process.map_memory(8192, PROT_READ | PROT_WRITE), data = page + 4096;
		for (const auto &[at, target] : {std::pair{page, side.bind_thread}, std::pair{page + 0x10, side.unix_call}}) {
			std::vector<uint8_t> code{0x48, 0xb8};
			for (int shift = 0; shift < 64; shift += 8)
				code.push_back(uint8_t(target >> shift));
			code.insert(code.end(), {0xff, 0xe0});
			process.write_memory(at, code);
		}
		process.protect_memory(page, 4096, PROT_READ | PROT_EXEC);
		auto put = [&](uint64_t at, const void *bytes, size_t size) {
			process.write_memory(at, std::span(static_cast<const uint8_t *>(bytes), size));
		};
		auto call = [&](uint64_t entry, std::initializer_list<uint64_t> words) {
			const auto result = process.call(entry, std::vector<uint64_t>(words), timeout);
			check(result.stop == raven::NativeStop::returned, "a call into the guest did not return");
			return result.value;
		};
		auto unix_call = [&](uint64_t function, uint64_t arguments) { return call(page + 0x10, {function, arguments}); };
		auto open_library = [&](const char *name) {
			put(data + 0x200, name, std::strlen(name) + 1);
			const uint64_t record = data + 0x200;
			put(data + 0x100, &record, 8);
			return unix_call(side.open_library, data + 0x100);
		};
		auto find_symbol = [&](uint64_t library, const char *name) {
			put(data + 0x280, name, std::strlen(name) + 1);
			const uint64_t record[2] = {library, data + 0x280};
			put(data + 0x100, record, sizeof record);
			return unix_call(side.find_symbol, data + 0x100);
		};
		call(page, {selector});
		// The C library itself: its getpid makes a system call, which is the guest's own process's.
		const uint64_t getpid = find_symbol(open_library("libc.so.6"), "getpid");
		check(getpid != 0 && pid_t(unix_call(getpid, 0)) == guest, "getpid in the guest answered another process");

		// The Vulkan loader, loaded from disk into the guest, answers there.
		const uint64_t vulkan = open_library("libvulkan.so.1");
		const uint64_t enumerate = vulkan ? find_symbol(vulkan, "vkEnumerateInstanceVersion") : 0;
		check(enumerate != 0 && unix_call(enumerate, data + 0x300) == 0, "vkEnumerateInstanceVersion failed in the guest");
		uint32_t version = 0;
		check(process.read_alone(data + 0x300, &version, sizeof version) && (version >> 22) >= 1, "the guest's loader gave no version");

		// Windows code still runs after the Linux calls: the jump to unix_call, made to run getpid again.
		check(pid_t(unix_call(getpid, 0)) == guest, "Windows code stopped reaching the Linux side");
		std::cout << "Linux side in the guest: C library and Vulkan loader loaded and called from Windows code, Vulkan " << (version >> 22)
			<< "." << ((version >> 12) & 0x3ff) << '\n';
		return 0;
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}

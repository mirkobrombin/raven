#pragma once

#include "cpu/linux_side.h"
#include "native_cpu.h"

#include <string>
#include <vector>

namespace raven {

// The runtime's way into the Linux side of a guest born with the host's C library (see linux_side.h). It calls the side's functions as
// Windows code does, from a page of its own: bind_thread at 0 of it, unix_call at 0x10. The page after it holds the records the calls
// take, and its first half is free for the caller's own.
class LinuxReach {
public:
	explicit LinuxReach(NativeProcess &process);
	~LinuxReach();
	LinuxReach(const LinuxReach &) = delete;
	LinuxReach &operator=(const LinuxReach &) = delete;

	const raven_linux_side &side() const { return linux_side; }
	// Where the caller's records may lie: 2048 bytes.
	uint64_t records() const { return page + 4096; }
	uint64_t bind_thread(uint64_t selector);
	uint64_t unix_call(uint64_t function, uint64_t record);
	uint64_t open(const std::string &name);
	uint64_t symbol(uint64_t library, const std::string &name);
	// What dlerror says of the last failure to open or find, empty without one.
	std::string error();
	void put(uint64_t at, const void *bytes, size_t size);
	std::string string(uint64_t address);
	// Code that goes on at `target`: mov rax, target; jmp rax.
	static std::vector<uint8_t> jump(uint64_t target);

private:
	NativeProcess &process;
	raven_linux_side linux_side{};
	uint64_t page = 0;
	uint64_t call(uint64_t entry, std::initializer_list<uint64_t> arguments);
	uint64_t named(uint64_t function, std::initializer_list<uint64_t> words, const std::string &name);
};

}

#pragma once

#include "environment.h"
#include "objects.h"
#include "threads.h"

#include <map>

namespace raven {

// Thread and wait services of a 32-bit process: stdcall arguments are read from the guest stack.
class NativeX86Threads {
public:
	NativeX86Threads(NativeProcess &process, NativeEnvironment &environment, NativeObjects &objects, NativeThreads &threads);
	bool dispatch(std::string_view name);
	static std::span<const std::pair<std::string_view, uint32_t>> exports();

private:
	NativeProcess &process;
	NativeEnvironment &environment;
	NativeObjects &objects;
	NativeThreads &threads;
	// A critical section is in the guest's memory alone, where the program's threads take and leave it without a call.
	struct Section {
		uint32_t count = 0, depth = 0, owner = 0;
		uint32_t free = 0;
	};
	Section section(uint64_t address) const;
	// Takes the section for a thread if it can have it now; `waited` tells that others go on waiting for it.
	bool take_section(uint64_t address, uint32_t id, bool waited);
	// Waits until nobody holds the section, which it marks as waited for.
	void await_section(uint64_t address);
	// How many threads wait for each section here.
	std::map<uint64_t, unsigned> waiters;
	// The debug data every section points at: callers that force it write the section's name there.
	uint64_t section_debug = 0;
};

}

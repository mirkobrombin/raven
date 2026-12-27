#include "x86_thread_api.h"
#include "child_process.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <sys/mman.h>

namespace raven {

namespace {

constexpr std::array<std::pair<std::string_view, uint32_t>, 22> thread_exports{{
	{"CreateThread", 6}, {"DeleteCriticalSection", 1}, {"EnterCriticalSection", 1}, {"ExitThread", 1}, {"GetCurrentThreadStackLimits", 2}, {"GetExitCodeThread", 2},
	{"InitializeCriticalSection", 1}, {"InitializeCriticalSectionAndSpinCount", 2}, {"InitializeCriticalSectionEx", 3}, {"LeaveCriticalSection", 1}, {"ResumeThread", 1},
	// The ntdll forms of the same calls, which programs that name the RTL directly (vox.dll among them) import: a status instead of the
	// last error, and the same sections as the kernel32 forms.
	{"RtlDeleteCriticalSection", 1}, {"RtlEnterCriticalSection", 1}, {"RtlInitializeCriticalSection", 1}, {"RtlInitializeCriticalSectionAndSpinCount", 2},
	{"RtlInitializeCriticalSectionEx", 3}, {"RtlLeaveCriticalSection", 1}, {"RtlTryEnterCriticalSection", 1},
	{"Sleep", 1}, {"SwitchToThread", 0}, {"TryEnterCriticalSection", 1},
}};

constexpr uint32_t still_active = 259;

}

NativeX86Threads::NativeX86Threads(NativeProcess &process, NativeEnvironment &environment, NativeObjects &objects, NativeThreads &threads)
	: process(process), environment(environment), objects(objects), threads(threads)
{
}

std::span<const std::pair<std::string_view, uint32_t>> NativeX86Threads::exports()
{
	return thread_exports;
}

// LockCount as the guest's own functions keep it (see raven-rtl/x86_kernel.c); RecursionCount and OwningThread follow it.
constexpr uint32_t section_free = UINT32_MAX, section_held = uint32_t(-2), section_waited = uint32_t(-6);

NativeX86Threads::Section NativeX86Threads::section(uint64_t address) const
{
	Section fields;
	std::memcpy(&fields, process.read_memory(address + 4, 12).data(), 12);
	// Memory nobody set up is a section nobody holds.
	fields.free = fields.count == section_free || (!fields.count && !fields.depth && !fields.owner);
	return fields;
}

bool NativeX86Threads::take_section(uint64_t address, uint32_t id, bool waited)
{
	const auto now = section(address);
	const bool nested = now.owner == id && now.depth;
	if (!nested && (!now.free || process.compare_exchange(address + 4, now.count, waited ? section_waited : section_held, 4) != now.count))
		return false;
	const uint32_t fields[2] = {nested ? now.depth + 1 : 1, id};
	process.write_memory(address + 8, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(fields), sizeof fields));
	return true;
}

void NativeX86Threads::await_section(uint64_t address)
{
	const auto now = section(address);
	// The mark sends the holder to the runtime when it leaves, which looks at this wait again.
	if (!now.free && now.count != section_waited && process.compare_exchange(address + 4, now.count, section_waited, 4) != now.count)
		return;
	threads.block([this, address] {
		const auto then = section(address);
		return then.free || then.count != section_waited;
	}, std::nullopt, false, true);
}

bool NativeX86Threads::dispatch(std::string_view name)
{
	const auto known = std::find_if(thread_exports.begin(), thread_exports.end(), [&](const auto &item) { return item.first == name; });
	if (known == thread_exports.end())
		return false;
	const auto args = process.api_arguments(known->second);
	if (name == "CreateThread") {
		const uint32_t flags = uint32_t(args[4]);
		if (flags & ~uint32_t(0x4 | 0x10000)) {
			environment.set_last_error(87);
			process.return_api(0);
			return true;
		}
		// Of the security attributes only bInheritHandle counts, after the length and the descriptor pointer.
		uint32_t inherit = 0;
		if (args[0])
			std::memcpy(&inherit, process.read_memory(args[0] + 8, 4).data(), 4);
		std::shared_ptr<GuestThread> thread;
		try {
			thread = threads.create(args[2], args[3], args[1] ? args[1] : 1024 * 1024, flags & 4);
		} catch (const std::runtime_error &) {
			environment.set_last_error(8);
			process.return_api(0);
			return true;
		}
		auto object = std::make_shared<ThreadObject>(thread);
		const auto made = objects.add_object(object);
		if (made.status) {
			threads.terminate(thread, 0);
			environment.set_last_error(8);
			process.return_api(0);
			return true;
		}
		objects.set_inherit(made.value, inherit != 0);
		if (args[5]) {
			const uint32_t id = thread->id;
			process.write_memory(args[5], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&id), 4));
		}
		process.return_api(made.value);
	} else if (name == "ExitThread") {
		threads.exit_current(uint32_t(args[0]));
	} else if (name == "GetExitCodeThread") {
		// A thread of another process reports through the socket its process writes the exit code to.
		if (const auto remote = objects.object_as<RemoteThreadObject>(args[0])) {
			const uint32_t code = remote->code().value_or(still_active);
			process.write_memory(args[1], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&code), 4));
			process.return_api(1);
			return true;
		}
		// The handle table says what the handle is now: a value can be reused after the thread it named was closed.
		const auto object = objects.object_as<ThreadObject>(args[0]);
		if (!object) {
			environment.set_last_error(6);
			process.return_api(0);
			return true;
		}
		const auto &thread = *object->thread;
		const uint32_t code = thread.state == GuestThread::State::done ? thread.exit_code : still_active;
		process.write_memory(args[1], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&code), 4));
		process.return_api(1);
	} else if (name == "GetCurrentThreadStackLimits") {
		// The whole allocation, guard pages included: from DeallocationStack up to the base in the thread block.
		const auto teb = threads.current().teb;
		const auto low = process.read_memory(teb + 0xe0c, 4), high = process.read_memory(teb + 0x04, 4);
		process.write_memory(args[0], low);
		process.write_memory(args[1], high);
		process.return_api(0);
	} else if (name == "ResumeThread") {
		if (const auto child = objects.object_as<ChildThreadObject>(args[0])) {
			process.return_api(child->resume());
			return true;
		}
		const auto object = objects.object_as<ThreadObject>(args[0]);
		if (!object) {
			environment.set_last_error(6);
			process.return_api(UINT32_MAX);
			return true;
		}
		const auto previous = object->thread->suspend_count;
		threads.resume(*object->thread);
		process.return_api(uint32_t(previous));
	} else if (name == "Sleep") {
		const uint32_t milliseconds = uint32_t(args[0]);
		if (!milliseconds) {
			threads.yield();
		} else {
			std::optional<std::chrono::steady_clock::time_point> wake;
			if (milliseconds != UINT32_MAX)
				wake = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
			threads.block([] { return false; }, wake);
		}
		process.return_api(0);
	} else if (name == "DeleteCriticalSection" || name == "RtlDeleteCriticalSection") {
		const uint32_t fields[3] = {section_free, 0, 0};
		process.write_memory(args[0] + 4, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(fields), sizeof fields));
		process.return_api(0);
	} else if (name == "InitializeCriticalSection" || name == "InitializeCriticalSectionAndSpinCount" || name == "InitializeCriticalSectionEx" ||
		name == "RtlInitializeCriticalSection" || name == "RtlInitializeCriticalSectionAndSpinCount" || name == "RtlInitializeCriticalSectionEx") {
		const bool extended = name == "InitializeCriticalSectionEx" || name == "RtlInitializeCriticalSectionEx";
		const bool rtl = name.starts_with("Rtl");
		// The high byte contains the flags; lower bits do not affect initialization.
		if (extended && ((uint32_t(args[2]) & 0xff000000U) & ~0x1f000000U)) {
			if (!rtl)
				environment.set_last_error(87);
			process.return_api(rtl ? 0xc000000dU : 0);
			return true;
		}
		const bool no_debug = extended && (uint32_t(args[2]) & 0x01000000U);
		if (!no_debug && !section_debug)
			section_debug = process.map_memory(4096, PROT_READ | PROT_WRITE);
		// The fields Windows keeps: DebugInfo, LockCount (-1 when free), RecursionCount, OwningThread, LockSemaphore and SpinCount.
		const uint32_t spin = name == "InitializeCriticalSection" || name == "RtlInitializeCriticalSection" ? 0U : uint32_t(args[1]);
		const uint32_t fields[6] = {no_debug ? UINT32_MAX : uint32_t(section_debug), UINT32_MAX, 0, 0, 0, spin};
		process.write_memory(args[0], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(fields), sizeof fields));
		process.return_api(rtl ? 0 : name == "InitializeCriticalSection" ? 0 : 1);
	} else if (name == "EnterCriticalSection" || name == "TryEnterCriticalSection" ||
		name == "RtlEnterCriticalSection" || name == "RtlTryEnterCriticalSection") {
		const bool trying = name == "TryEnterCriticalSection" || name == "RtlTryEnterCriticalSection";
		const uint32_t id = threads.current_id();
		// A served call can neither wait nor exchange a word: it is asked again as one that stops the program.
		if (process.serving()) {
			process.decline_served();
			return true;
		}
		const bool taken = take_section(args[0], id, waiters.contains(args[0]));
		if (taken || trying) {
			process.return_api(taken && trying);
			return true;
		}
		++waiters[args[0]];
		do
			await_section(args[0]);
		while (!take_section(args[0], id, waiters[args[0]] > 1));
		if (!--waiters[args[0]])
			waiters.erase(args[0]);
		process.return_api(0);
	} else if (name == "LeaveCriticalSection" || name == "RtlLeaveCriticalSection") {
		const auto now = section(args[0]);
		const bool last = now.depth <= 1;
		const uint32_t fields[3] = {last ? section_free : now.count, last ? 0 : now.depth - 1, last ? 0 : now.owner};
		// The count goes last: once it says free, another thread writes the others.
		process.write_memory(args[0] + 8, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&fields[1]), 8));
		if (last)
			process.write_memory(args[0] + 4, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(fields), 4));
		process.return_api(0);
	} else if (name == "SwitchToThread") {
		process.return_api(threads.yield());
	}
	return true;
}

}

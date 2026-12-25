#pragma once

#include "argument_cursor.h"
#include "child_process.h"
#include "kernel_context.h"
#include "threads.h"

#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// OpenCL.dll over the host's own OpenCL, found when a program first asks for it. The objects a program holds are numbers that stand for the
// host's, and memory moves between the two through copies, which reach the program before it can learn that the command behind them is done.

namespace raven::opencl {

enum class Kind : uint8_t { platform, device, context, queue, memory, sampler, program, kernel, event };

// The errors the calls here find by themselves.
enum Error : int32_t {
	success = 0, device_not_found = -1, out_of_resources = -5, invalid_value = -30, invalid_platform = -32, invalid_device = -33, invalid_context = -34,
	invalid_queue = -36, invalid_host_pointer = -37, invalid_memory = -38, invalid_sampler = -41, invalid_program = -44, invalid_kernel = -48,
	invalid_argument_value = -50, invalid_argument_size = -51, invalid_wait_list = -57, invalid_event = -58, invalid_operation = -59,
	platform_not_found = -1001
};

// The host's library. Every parameter of OpenCL is a number or a pointer, so one shape of call serves all of its functions.
class Library {
public:
	static Library &instance();
	bool there() const { return handle != nullptr; }
	void *symbol(const char *name) const;
	template<typename... Words> int32_t status(const char *name, Words... words) const
	{
		auto *const function = symbol(name);
		return function ? int32_t(reinterpret_cast<int64_t (*)(decltype(uint64_t(words))...)>(function)(uint64_t(words)...)) : int32_t(invalid_operation);
	}
	// A function that gives an object back and its error through the last parameter.
	template<typename... Words> uint64_t make(const char *name, int32_t &error, Words... words) const
	{
		auto *const function = symbol(name);
		error = invalid_operation;
		return function ? reinterpret_cast<uint64_t (*)(decltype(uint64_t(words))..., int32_t *)>(function)(uint64_t(words)..., &error) : 0;
	}

private:
	Library();
	void *handle = nullptr;
};

template<typename T> uint64_t at(const T *data) { return reinterpret_cast<uint64_t>(data); }

// The objects a program was given, under numbers of 32 bits for both widths.
class Handles {
public:
	uint64_t give(uint64_t host, Kind kind);
	// The host's object; nothing for a number that stands for none of this kind.
	std::optional<uint64_t> take(uint64_t guest, Kind kind) const;
	// The same for any kind a kernel can take as an argument.
	std::optional<uint64_t> take_argument(uint64_t guest) const;
	void forget(uint64_t host, Kind kind);

private:
	struct Entry {
		uint64_t host;
		Kind kind;
	};
	mutable std::mutex lock;
	std::unordered_map<uint64_t, Entry> entries;
	std::map<std::pair<uint64_t, Kind>, uint64_t> numbers;
	uint64_t last = 0x7c100000;
};

// Rows of bytes at even distances, as a buffer, a part of one or an image has them in memory.
struct Shape {
	uint64_t offset = 0, row = 0, rows = 1, row_pitch = 0, slices = 1, slice_pitch = 0;
	uint64_t extent() const { return row && rows && slices ? offset + (slices - 1) * slice_pitch + (rows - 1) * row_pitch + row : 0; }
};

// A copy that goes with a command of the host: what it reads goes to the program once the command is done, and what it writes from stays
// until then.
struct Transfer {
	uint64_t event = 0;
	std::vector<uint8_t> bytes;
	// A mapping's memory, which the host's library owns; otherwise the bytes above.
	const uint8_t *mapped = nullptr;
	uint64_t guest = 0;
	Shape shape;
	bool to_guest = false;
};

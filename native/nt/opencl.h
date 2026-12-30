#pragma once

#include "argument_cursor.h"
#include "child_process.h"
#include "component_function.h"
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

struct Mapping {
	uint64_t memory = 0, guest = 0;
	uint8_t *host = nullptr;
	Shape shape;
	bool written = false, own = false;
};

struct EventCallback {
	uint64_t event = 0, guest_event = 0, function = 0, user = 0;
	int32_t wanted = 0;
};

// What a program made to share with a drawing library: a context over a device of Direct3D or a context of OpenGL, or an object over one
// of theirs. The version is that of Direct3D, 10 or 11, or 0 for OpenGL.
struct Shared {
	uint64_t resource = 0;
	uint32_t part = 0, version = 0;
	// The references the program holds itself: the host's objects hold some to each other too.
	uint32_t holds = 1;
	// The device context that goes with a context of OpenGL.
	uint64_t surface = 0;
};

struct State {
	KernelContext &context;
	const Library &library = Library::instance();
	Handles handles;
	std::mutex lock;
	std::vector<Transfer> transfers;
	std::vector<Mapping> mappings;
	// The memory a program keeps itself and gave to an object, by the host's object.
	std::unordered_map<uint64_t, uint64_t> host_pointers;
	// The references a program took to an event beside the one it got it with, by the host's event.
	std::unordered_map<uint64_t, uint32_t> event_holds;
	std::map<uint32_t, EventCallback> callbacks;
	// Contexts and memory objects by the host's object, and what the events of the calls that share them say of their command.
	std::map<std::pair<Kind, uint64_t>, Shared> shared;
	std::unordered_map<uint64_t, uint32_t> labels;
	ComponentFunctions sharing{u"raven-clinterop.dll"};
	uint32_t last_callback = 0;

	explicit State(KernelContext &context) : context(context) {}
	// Runs work of the host that may wait, while the other threads of the program go on.
	int32_t aside(std::function<int32_t()> work);
	// Hands over what the commands done by now have read, and drops the copies they are through with.
	void settle(ApiCall &call);
	// Waits for the commands that still read into this memory of the program.
	void settle_range(ApiCall &call, uint64_t from, uint64_t to);
	int32_t wait(ApiCall &call, std::vector<uint64_t> events);
	std::vector<uint8_t> gather(ApiCall &call, uint64_t guest, const Shape &shape) const;
	void scatter(ApiCall &call, const Transfer &transfer) const;
	std::optional<Shared> shares(Kind kind, uint64_t host);
	// Counts a reference the program took to or gave up on what it shares; true when that was the last.
	bool count_shared(Kind kind, uint64_t host, bool more);
	// Calls the component that shares with the drawing libraries.
	uint64_t share(std::string_view function, std::vector<uint64_t> arguments);
};

// The parameters of a call, with the objects and lists among them.
class Parameters : public ArgumentCursor {
public:
	Parameters(State &state, ApiCall &call) : ArgumentCursor(call), state(state) {}
	uint64_t pointer() { return word(); }
	uint64_t size() { return word(); }
	// The host's object, none for a null one; one the program does not have fails the call.
	uint64_t object(Kind kind);
	std::vector<uint64_t> objects(uint64_t count, Kind kind, int32_t error);
	std::vector<uint64_t> wait_list();
	std::vector<uint64_t> sizes(uint64_t count, bool needed = true);

	void refuse(int32_t error) { if (!refused) refused = error; }
	void store_error(uint64_t address, int32_t error) { if (address) call.store<int32_t>(address, error); }
	void store_object(uint64_t address, uint64_t host, Kind kind) { if (address) call.store_pointer(address, state.handles.give(host, kind)); }
	// Ends a call that gives an object.
	void made(uint64_t host, Kind kind, uint64_t error_at, int32_t error);
	void done(int32_t error) { call.ret(uint32_t(error)); }

	State &state;
	int32_t refused = 0;
};

using Handler = std::function<void(Parameters &)>;
// Adds a handler of a function with this many parameters, so many of them 64 bits wide, that first hands over what is done.
class Adder {
public:
	Adder(ApiRegistry &registry, std::shared_ptr<State> state) : registry(registry), state(std::move(state)) {}
	void operator()(std::string_view name, uint32_t parameters, uint32_t wide, Handler handler) const;
	ApiRegistry &registry;
	const std::shared_ptr<State> state;
};

std::vector<uint8_t> host_value(const State &state, const char *function, std::initializer_list<uint64_t> objects, uint32_t what, int32_t &error);
template<typename T> T host_number(const State &state, const char *function, uint64_t object, uint32_t what)
{
	int32_t error = 0;
	const auto bytes = host_value(state, function, {object}, what, error);
	T value{};
	if (!error && bytes.size() >= sizeof value)
		std::memcpy(&value, bytes.data(), sizeof value);
	return value;
}

// A context for the program out of the host's, with the device of Direct3D it named; its error otherwise.
void made_context(Parameters &given, uint64_t context, const Shared &with, uint64_t error_at, int32_t error);
// The answer to a question about what is shared, which the host's library cannot give; false for any other.
bool answer_shared(Parameters &given, Kind kind, uint64_t object, uint32_t what, std::vector<uint8_t> &bytes, int32_t &error);

void add_questions(const Adder &add);
void add_memory(const Adder &add);
void add_commands(const Adder &add);
void add_programs(const Adder &add);
void add_sharing(const Adder &add);
bool shares_by_name(std::string_view name);

}

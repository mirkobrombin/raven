#pragma once

#include "environment.h"

#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <string>
#include <string_view>
#include <unordered_map>

namespace raven {

// Raised by guest-memory accessors when the guest passed a pointer that cannot be read or written.
struct ApiFault {};
// Thrown by a call served beside the turn (ApiCall::alone) that needs what only the turn gives, such as memory the child cannot be reached
// at directly: the call is then answered the usual way, from the start.
struct ApiNeedsTurn {};
// Thrown by a handler that leaves a call to the providers after its registry, for the cases they keep: the registry then reports the
// call as not its own.
struct ApiDeclined {};

// One guest call of a native API: argument words, the return value and bounds-checked guest memory.
// The text a guest pointer addresses when it holds a short run of printable characters, narrow or wide; empty otherwise. For traces.
std::string describe_text(NativeProcess &process, uint64_t address);

class ApiCall {
public:
	ApiCall(NativeProcess &process, NativeEnvironment &environment, std::vector<uint64_t> arguments);
	uint64_t operator[](size_t index) const { return arguments.at(index); }
	// The same call with other arguments, for a handler that answers through another one.
	ApiCall with(std::vector<uint64_t> words) const;
	// Memory of the host that this call, and the calls made from it, read and write as the guest's at the address returned: arguments
	// converted for another handler, and the answers it leaves for this one.
	uint64_t lend(std::vector<uint8_t> bytes);
	std::span<const uint8_t> lent(uint64_t address) const;
	size_t count() const { return arguments.size(); }
	uint32_t u32(size_t index) const { return uint32_t(arguments.at(index)); }
	int32_t i32(size_t index) const { return int32_t(arguments.at(index)); }
	// Sets the value the guest receives in RAX; handlers that return nothing leave it zero.
	void ret(uint64_t value) { result = value; }
	// Fails the call the way Windows does: sets the last error and returns the given failure value.
	void fail(uint32_t error, uint64_t value = 0);
	uint32_t last_error() const;
	void set_last_error(uint32_t error);

	std::vector<uint8_t> read(uint64_t address, size_t size) const;
	void read_into(uint64_t address, void *into, size_t size) const;
	void write(uint64_t address, std::span<const uint8_t> bytes) const;
	template<typename T> T load(uint64_t address) const
	{
		T value{};
		read_into(address, &value, sizeof(T));
		return value;
	}
	template<typename T> void store(uint64_t address, T value) const
	{
		write(address, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&value), sizeof(T)));
	}
	// A pointer-sized value for the guest: four bytes for a 32-bit program, eight for a 64-bit one.
	void store_pointer(uint64_t address, uint64_t value) const;
	uint64_t load_pointer(uint64_t address) const;
	// The size of a pointer in the guest: four bytes for a 32-bit program, eight for a 64-bit one.
	size_t pointer_width() const;
	// Zero-terminated guest strings; a string longer than limit characters faults the call.
	std::u16string wide(uint64_t address, size_t limit = 32768) const;
	std::string narrow(uint64_t address, size_t limit = 32768) const;
	// A guest string with its length beside it, which may lack the zero.
	std::u16string counted(uint64_t address, size_t length) const;
	// Copies text and a terminator when capacity allows; returns the characters required without the terminator.
	size_t put_wide(uint64_t address, std::u16string_view text, size_t capacity) const;
	size_t put_narrow(uint64_t address, std::string_view text, size_t capacity) const;

	NativeProcess &process;
	NativeEnvironment &environment;
	uint64_t result = 0;
	// Served beside the turn by a host thread that does not hold it: guest memory, and the last error in the block of the host thread's
	// own guest thread, are read and written straight from the child (see ApiNeedsTurn).
	bool alone = false;
	// Leaves the call to the providers after the registry, as throwing ApiDeclined does but without the cost of a throw: for a handler
	// that declines often, returns at once and is reached only from the registry.
	void decline() { declined_call = true; }
	bool declined() const { return declined_call; }
	// Made by another call to be answered in its place: the registry looks at the first call alone, so this one cannot be left to it.
	bool inner() const { return inner_call; }

private:
	bool declined_call = false, inner_call = false;
	uint8_t *lent_at(uint64_t address, size_t size) const;
	// How many of the bytes wanted at an address can be read at once: a loan ends where its bytes do.
	size_t readable(uint64_t address, size_t wanted) const;
	std::vector<uint64_t> arguments;
	std::shared_ptr<std::vector<std::vector<uint8_t>>> loans;
};

// The name of the API call being served, for diagnostics: each host thread serves calls of its own, so each has its own.
extern thread_local const char *api_in_progress;

using ApiHandler = std::function<void(ApiCall &)>;

// Name-keyed API handlers. The argument count is the number of words the handler may read.
// The Windows error for a Linux one.
uint32_t windows_error(int error);
// The Windows error of a call whose handler threw: guest memory it does not own, a file system failure, a damaged structure that makes
// a container refuse. Nothing for a failure of the runtime itself, which must stop the process.
std::optional<uint32_t> call_failure(const std::exception &failure, std::string_view name);

class ApiRegistry {
public:
	void add(std::string_view name, uint32_t arguments, ApiHandler handler);
	// Makes room for so many calls at once.
	void reserve(size_t calls) { entries.reserve(calls); }
	// Puts a handler in front of the one there is, which it gets to answer through; with none, that leaves the call to the providers after
	// the registry.
	void wrap(std::string_view name, uint32_t arguments, std::function<void(ApiCall &, const ApiHandler &previous)> handler);
	// Handlers added at the first look for a name `named` says is one of theirs: a family of thousands that few programs call.
	void later(bool (*named)(std::string_view name), std::function<void(ApiRegistry &)> fill);
	struct Entry {
		uint32_t arguments;
		ApiHandler handler;
		bool kernel = false, desktop = false;
	};
	bool has(std::string_view name) const { return entry(name); }
	// What is registered under a name, null for nothing: it stays where it is as long as the registry.
	const Entry *entry(std::string_view name) const;
	// The handler and word count registered under a name, for adapters that reuse it.
	std::optional<std::pair<uint32_t,ApiHandler>> find(std::string_view name) const;
	// The handler under a name that one of the runtime's own calls answers through: a missing one is a mistake of the runtime.
	const ApiHandler &handler(std::string_view name) const;
	// Runs the handler for an API trap; false when no handler is registered under this name.
	// For a 32-bit caller, the pseudo handles -1 and -2 arrive sign-extended, as the handlers of a 64-bit process expect them.
	bool dispatch(NativeProcess &process, NativeEnvironment &environment, std::string_view name, bool widen_handles = false) const;
	// The handlers added while this is set act on kernel objects alone (waits, threads, synchronization): their calls are answered
	// without the desktop lock, which they take themselves where they reach a thread's message queue.
	void set_kernel(bool kernel) { adding_kernel = kernel; }
	bool kernel(std::string_view name) const;
	// The handlers added while this is set reach windows or drawing themselves, and are answered under the desktop lock; the others reach
	// the desktop only through the kernel's hooks, which take the lock, and are answered without it.
	void set_desktop(bool desktop) { adding_desktop = desktop; }
	bool desktop(std::string_view name) const;

private:
	struct NameHash {
		using is_transparent = void;
		size_t operator()(std::string_view name) const { return std::hash<std::string_view>{}(name); }
	};
	// Every call of the program looks its name up here, some more than once.
	std::unordered_map<std::string, Entry, NameHash, std::equal_to<>> entries;
	struct Later;
	std::shared_ptr<Later> late;
	bool adding_kernel = false, adding_desktop = false;
};

}

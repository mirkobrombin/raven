#pragma once

#include "code_cache.h"
#include "cpu_state.h"
#include "guest_memory.h"
#include "translator.h"

#include <cstdint>
#include <functional>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace raven::translate {

struct RunResult {
	ExitReason reason = ExitReason::none;
	// RAX when the guest returned, the code a native function stopped it with, or the guest address of the exit otherwise.
	uint64_t value = 0;
	// RSP where the run ended: CpuState has the caller's again.
	uint64_t rsp = 0;
	// After ExitReason::memory_fault: whether the access was a write, as an x86 CPU reports it. An instruction that reads and writes its
	// operand counts as one.
	bool write = false;
};

struct RuntimeStats {
	uint64_t runs = 0;
	uint64_t lookup_misses = 0;
	uint64_t chains = 0;
	uint64_t invalidated_blocks = 0;
	uint64_t cache_loaded_blocks = 0;
	// Nanoseconds spent translating, and spent placing blocks loaded from an ahead-of-time cache.
	uint64_t translate_ns = 0;
	uint64_t cache_load_ns = 0;
};

// Enters translated code at code, with the CpuState translated code sees at state, through the enter trampoline at trampoline, and
// returns the exit reason. Every address is one translated code uses. Without a runner the runtime calls the trampoline in this
// process; a VM's runner resumes a vCPU instead.
class CodeRunner {
public:
	virtual ~CodeRunner() = default;
	virtual uint32_t enter(uint64_t trampoline, uint64_t state, uint64_t code) = 0;
	// Called from another host thread after the runtime unlinked and unpublished code: returns once code this runner is running has
	// passed a context synchronization event since the call, or at once when it runs none. Then it can no longer enter that code.
	virtual void quiesce() {}
	// Runs work while no other guest thread of the VM runs translated code, for a locked instruction no host atomic covers (locked.h).
	// Without a runner the runtime runs its first thread alone, so work just runs.
	virtual void exclusive(const std::function<void()> &work) { work(); }
	// Whether the host code an exit returns to needs its own FPCR back. A vCPU's dispatcher does no floating point, so there FPCR can
	// keep the guest's from one run to the next and entry skips setting it again.
	virtual bool restores_host_fpcr() const { return true; }
};

// Runs x64 code by translating it block by block: dispatch, the lookup table for indirect branches, chaining of direct branches,
// native functions behind thunks, and invalidation when guest code is written. The translations, the lookup table and the chains are
// shared by every guest thread of the runtime; each thread has its own CpuState and runner. Guest threads run translated code
// concurrently; the host side (translation, chaining, invalidation) runs on the host thread of whichever guest thread needs it, one at
// a time under the runtime's lock.
class Runtime {
	// Runtime data that goes back to the allocator with its owner, also when the owner's constructor throws.
	struct OwnedData {
		CodeAllocator &cache;
		CodeAllocator::Data data;
		OwnedData(CodeAllocator &cache, size_t size) : cache(cache), data(cache.allocate_data(size)) {}
		~OwnedData() { cache.free_data(data); }
		OwnedData(const OwnedData &) = delete;
		OwnedData &operator=(const OwnedData &) = delete;
	};

public:
	// One guest thread: its CpuState, which translated code sees at state_address(), and the runner that enters its code (none: this
	// process's own thread). Use it from one host thread at a time.
	class Thread {
	public:
		Thread(const Thread &) = delete;
		Thread &operator=(const Thread &) = delete;
		CpuState &state() { return cpu; }
		uint64_t state_address() const { return state_memory.data.address; }
		// Calls the guest function at address from native code, with up to four integer arguments, on the guest stack the state's RSP
		// names.
		RunResult call(uint64_t address, std::initializer_list<uint64_t> arguments = {});
		// From a native function: ends the current call with ExitReason::stopped once the function returns.
		void request_stop(uint64_t code);
		// For whoever learns that this thread's load or store at registers.pc faulted on guest memory at address; write is what the CPU
		// says it was (ESR_ELx's WnR). When translated code made it, or the guest core for it, registers become those to go on with, and it
		// returns true: the run ends with ExitReason::memory_fault, rip at the x64 instruction, exit_info the address, RunResult::write and
		// the guest as it was before that instruction (after the elements done, for a rep string instruction or a gather); or, when the
		// address is not canonical, with ExitReason::fault and the FaultKind x86 raises. A flag that no instruction reads from there on
		// before another sets it may have any value. In an x87 run's fast form the thread goes on in the other form instead, which faults
		// again. False, with registers as they were, for any other code: the host's, a native thunk, ARM64EC code. Call it on the thread's
		// own host thread, in a signal handler too: translated code holds no lock of the runtime.
		bool leave_at_fault(HostRegisters &registers, uint64_t address, bool write);

	private:
		friend class Runtime;
		Thread(Runtime &runtime, CodeRunner *runner);
		Runtime &runtime;
		CodeRunner *runner;
		OwnedData state_memory;
		CpuState &cpu;
		unsigned depth = 0;
		// Of the last fault: RunResult::write.
		bool fault_write = false;
		uint32_t enter_code(const uint8_t *code);
		RunResult run();
	};

	// The first guest thread runs on runner.
	Runtime(GuestMemory &memory, CodeAllocator &cache, TranslatorOptions options = {}, CodeRunner *runner = nullptr);
	~Runtime();
	Runtime(const Runtime &) = delete;
	Runtime &operator=(const Runtime &) = delete;

	// Another guest thread, running on runner, until remove_thread or the runtime's end. Only threads with a runner can be added, and
	// not once native functions are bound: in this process the runtime runs its first thread alone (the fault handler's state and the
	// natives' stops are not per thread).
	Thread &add_thread(CodeRunner *runner);
	// Before its runner goes. Not the first thread.
	void remove_thread(Thread &thread);
	Thread &main_thread() { return *first; }
	// The first thread's.
	CpuState &state() { return first->state(); }
	uint64_t state_address() const { return first->state_address(); }
	const TranslationStats &translation_stats() const { return translation; }
	const RuntimeStats &stats() const { return counters; }
	// The runtime whose guest code is running on this thread, for native functions that need it.
	static Runtime *current();
	// Whether this CPU has FEAT_AFP (host::alternate_floating_point); a runtime without a runner refuses to start without it. Tests
	// replace it to simulate a CPU that lacks it.
	static bool (*host_has_afp)();

	// Makes a guest call to address run function, taking integer_arguments x64 integer arguments; GuestMemory::is_native must agree.
	// Only without a runner: the thunk calls function in this process.
	void bind_native(uint64_t address, const void *function, unsigned integer_arguments);
	// The routines ARM64EC code reaches through the __os_arm64x_* slots of its CHPE metadata, placed once; native is every range of
	// ARM64EC code in the process (indirect calls from native code check their target against it), the same on every call. Calls
	// between x64 and native code then stay in translated and native code: x64 calls and returns into native code go through stubs
	// placed when first reached.
	struct Arm64ecRoutines {
		uint64_t dispatch_call = 0, dispatch_ret = 0, check_icall = 0, unsupported = 0;
	};
	Arm64ecRoutines arm64ec_routines(std::span<const std::pair<uint64_t, uint64_t>> native);
	// Thread::call on the guest thread running on this host thread, or on the first thread.
	RunResult call(uint64_t address, std::initializer_list<uint64_t> arguments = {});
	void request_stop(uint64_t code);

	// Translates the block at address now, as an ahead-of-time pass over an image does; returns its guest size, 0 when there is none.
	uint32_t translate_ahead(uint64_t address);
	// Where the translation of the block at address sits in the code cache, or nullptr.
	const void *translated_code(uint64_t address) const;
	// The x64 instruction the word of translated code at host belongs to, also in a translation dropped since; nullopt when host is not
	// in the translation of a block. A block that ends without a branch leaves with words that belong to the address after it.
	std::optional<uint64_t> guest_instruction(uint64_t host) const;

	// A guest write reached guest code at address: drops every translation of the granule holding it. On return no guest thread reaches
	// them through a chain or the lookup table, and every other guest thread's runner has been quiesced. A thread inside one, or one
	// that got its address from the runtime just before and is about to enter it, runs that block once to its end (it has no backward
	// branch of its own) and leaves it.
	void code_written(uint64_t address);

	// The ahead-of-time cache: every block translated so far, keyed by key (the image hash, its base and the options).
	void save_cache(const std::filesystem::path &path, uint64_t key) const;
	// Places the blocks of a cache whose key matches; returns how many.
	size_t load_cache(const std::filesystem::path &path, uint64_t key);
	// The key of a cache for an image: its bytes, where it was mapped, the translator's version and the options that change code.
	static uint64_t cache_key(std::span<const uint8_t> image, uint64_t base, const TranslatorOptions &options);

private:
	struct Block {
		uint64_t guest_start;
		uint32_t guest_size;
		uint8_t *host;
		std::vector<BlockExit> exits;
		std::vector<uint32_t> code;
		// Its part of placed_origins.
		uint32_t origins;
		uint32_t origins_size;
		// Branches in other blocks chained to this one: their execute addresses and the original word to restore.
		std::vector<std::pair<uint8_t *, uint32_t>> incoming;
	};

	GuestMemory &memory;
	CodeAllocator &cache;
	TranslatorOptions options;
	OwnedData lookup_memory;
	std::span<LookupEntry> lookup;
	TranslationStats translation;
	RuntimeStats counters;
	std::unordered_map<uint64_t, std::unique_ptr<Block>> blocks;
	std::map<uint64_t, std::vector<uint64_t>> blocks_by_granule;
	// Every block ever placed, in order of its place, and their origins one after the other. Dropped blocks stay: their code does, and a
	// guest thread may still be in it, even the one whose store dropped it.
	struct Placed {
		uint64_t host;
		uint64_t guest;
		uint32_t words;
		uint32_t origins;
	};
	std::vector<Placed> placed;
	std::vector<uint8_t> placed_origins;
	std::unordered_map<uint64_t, uint8_t *> natives;
	// Stubs into ARM64EC code, by native address.
	std::unordered_map<uint64_t, uint8_t *> native_stubs;
	Arm64ecRoutines arm64ec;
	std::vector<std::pair<uint64_t, uint64_t>> arm64ec_ranges;
	uint8_t *enter = nullptr;
	uint8_t *exit = nullptr;
	uint8_t *return_address = nullptr;
	uint8_t *x87_gate = nullptr;
	uint8_t *string_compare_gate = nullptr;
	uint64_t x87_core = 0;
	// The guest core in the code cache, [start, end).
	uint64_t core_start = 0, core_end = 0;
	uint64_t return_guest = 0;
	std::vector<std::unique_ptr<Thread>> threads;
	// threads.front(), kept apart: add_thread may move the vector while another thread reads it.
	Thread *first = nullptr;
	mutable std::mutex lock;

	void place_fixed_code();
	// Whether the trampolines give the host its FPCR back on exit (CodeRunner::restores_host_fpcr of the first thread's runner).
	bool restore_host_fpcr = true;
	uint8_t *place(const std::vector<uint32_t> &code);
	uint8_t *host_code(uint64_t guest);
	Block *translate(uint64_t guest);
	Block *install(TranslatedBlock &&translated);
	void remember(uint64_t guest, uint8_t *host);
	const Placed *placed_at(uint64_t host) const;
	std::optional<Origin> origin(const Placed &block, uint64_t host) const;
	void chain(uint8_t *site, uint64_t target);
	void invalidate(Block &block);
	Thread &calling_thread();
};

}

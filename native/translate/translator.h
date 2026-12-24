#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace raven::translate {

// How x86's total store order is kept on a host that orders memory more weakly.
enum class MemoryOrdering : uint8_t {
	// The CPU runs in TSO mode (a vCPU with ACTLR_EL1.TSOEN): plain loads and stores.
	hardware,
	// Loads are LDAPR and stores STLR (FEAT_LRCPC): load-load, load-store and store-store order kept, store-load free, as TSO allows.
	rcpc,
	// Plain accesses with DMB ISHLD after each load and DMB ISHST before each store, for hosts without FEAT_LRCPC.
	barriers,
};

// Whether consecutive x87 instructions get a second form that keeps the registers they use in host registers (BlockTranslator::x87_run).
enum class X87Runs : uint8_t {
	// Where it pays: from one instruction of arithmetic on.
	paying,
	// For the tests: wherever it exists, and nowhere.
	everywhere,
	none,
};

struct TranslatorOptions {
	MemoryOrdering ordering = MemoryOrdering::rcpc;
	// Whether accesses through RSP are ordered too. Another thread may read a stack it was given a pointer into, so the default keeps
	// them ordered; false is the faster mode Rosetta-like translators offer per application.
	bool order_stack = true;
	uint32_t max_instructions = 64;
	X87Runs x87_runs = X87Runs::paying;
};

struct TranslationStats {
	uint64_t blocks = 0;
	uint64_t guest_instructions = 0;
	uint64_t host_words = 0;
	uint64_t barriers = 0;
	uint64_t ordered_loads = 0;
	uint64_t ordered_stores = 0;
	uint64_t plain_accesses = 0;
	uint64_t alignment_checks = 0;
};

// A branch the runtime may chain: word is the index of the b that leaves the block for target.
struct BlockExit {
	uint32_t word;
	uint64_t target;
};

// The x64 instruction a word of a block belongs to, and where the guest's registers are while the word runs: what a fault there needs.
struct Origin {
	enum class State : uint8_t {
		// In host registers as at a block's start, C the inverse of CF; or the same with C as CF.
		inverted_carry,
		carry,
		// Between x87 instructions that call the guest core one after the other: the general registers and the flags are in CpuState.
		saved,
		// In the fast form of x87 instructions (BlockTranslator::x87_run): none of them has happened yet as far as CpuState and guest
		// memory show. The code at restart puts the registers back and does them again in the other form.
		fast_x87,
	};
	// Offsets: from the block's x64 code, and from its host code in words.
	uint32_t guest = 0;
	uint32_t restart = 0;
	State state = State::inverted_carry;
	// The instruction writes its memory operand (writes_memory).
	bool write = false;
	bool operator==(const Origin &) const = default;
};

struct TranslatedBlock {
	uint64_t guest_start = 0;
	uint32_t guest_size = 0;
	uint32_t instructions = 0;
	std::vector<uint32_t> code;
	std::vector<BlockExit> exits;
	// The Origin of every word of code, as ranges of words in order. A range is its length, write and state (LEB128, the state in the
	// low two bits, write above them), how far its instruction is from the one of the range before (signed), and for fast_x87 how far
	// restart is from its start.
	std::vector<uint8_t> origins;
};

// The origin of a word of a block, from the block's origins on; nullopt when they end before it or are cut short.
std::optional<Origin> find_origin(std::span<const uint8_t> origins, uint32_t word);
// Whether origins is the ranges of exactly words words and nothing more, each within the block's code and guest_size.
bool origins_cover(std::span<const uint8_t> origins, uint32_t words, uint32_t guest_size);

struct CpuState;
struct HostRegisters;
struct Instruction;
enum class ExitReason : uint32_t;
// Whether the translator has code for the instruction; a block ends before one it has not.
bool translates(const Instruction &instruction);
// For an instruction the translator has code for: whether x86 reports a fault on its memory operand as a write whichever of its accesses
// faults here. It writes the operand then, after a load or a probe perhaps. False for push, pop, call and movs, which may have two: there
// the access that faults says it.
bool writes_memory(const Instruction &instruction);
// What the address of the instruction's memory operand must be a multiple of, or x86 raises #GP whatever the page allows: the operand's
// size for the aligned moves of SSE and AVX and for cmpxchg16b, 16 for the other SSE instructions with an operand of 16 bytes. 0 for
// everything else: the unaligned moves, the string compares, the other VEX instructions.
unsigned operand_alignment(const Instruction &instruction);

// Translates the x64 basic block at address, whose bytes start code. The code reaches the runtime only through CpuState (x23) and the
// exit protocol, so it can be copied anywhere: into the code cache now, or into an ahead-of-time cache file.
TranslatedBlock translate_block(std::span<const uint8_t> code, uint64_t address, const TranslatorOptions &options,
	TranslationStats &stats);

// The fixed code the runtime places once in the code cache.
// enter(CpuState *state, const void *code): saves the host's callee-saved registers, loads the guest's and branches to code.
// It also sets FPCR and FPSR from CpuState::mxcsr, each only when it differs, and loads XMM0-XMM15 into v0-v15. restore_host_fpcr:
// the host's FPCR is kept for the exit trampoline to give back; without it FPCR stays the guest's across exits.
std::vector<uint32_t> enter_trampoline(bool restore_host_fpcr = true);
// Reached with the exit reason in w9: stores the guest's registers and returns the reason from enter.
// It also stores v0-v15 and FPSR's exception flags in CpuState and, with restore_host_fpcr, gives the host its FPCR back.
std::vector<uint32_t> exit_trampoline(bool restore_host_fpcr = true);
// Where translated code calls the guest core's entry at entry (guest_core.h) with the operation in x9 and its memory operand's address
// in x16: it returns the entry's result in x9. The general registers and the flags are in CpuState meanwhile, where the core reads and
// writes those it may change; the others are there for a fault in the core, which may keep values of its own in their host registers.
// The core runs on the stack below CpuState::host_frame, not at sp: around ARM64EC code sp is the guest's stack, and the x64 frames
// below it are live.
std::vector<uint32_t> guest_core_gate(uint64_t entry);
// What the exit trampoline and the enter trampoline do with the general registers, for a fault that takes a guest thread out of
// translated code (Runtime::Thread::leave_at_fault). load_registers: the guest's registers and flags, from CpuState.
// leave_translated_code: the state, the reason and its detail where the exit trampoline expects them.
void load_registers(HostRegisters &registers, const CpuState &state);
void leave_translated_code(HostRegisters &registers, uint64_t state, ExitReason reason, uint64_t info);
// Code a guest call reaches when it calls native function: the x64 arguments go to the AAPCS64 argument registers, the result to RAX,
// and the guest's return address is taken as a ret would take it. Microsoft's ARM64EC names this direction an entry thunk.
std::vector<uint32_t> native_thunk(uint64_t function, unsigned integer_arguments);
// ARM64EC transitions, which translated code and native code reach without leaving the guest. x64 code calling native function goes
// to its entry thunk as Windows enters it; x64 code returning to native code at address goes on there.
std::vector<uint32_t> arm64ec_entry(uint64_t function, uint64_t thunk);
std::vector<uint32_t> arm64ec_resume(uint64_t address);
// The routines native code reaches through the __os_arm64x_* slots. dispatch_ret: an entry thunk returns to the x64 address in x30
// with RAX in x8. dispatch_call: an exit thunk calls the x64 function in x9 with the native return address in x30. check_icall: x11
// is an indirect call's target and x10 its exit thunk; x11 is left alone when the target is native (in one of the ranges), otherwise
// it becomes the exit thunk and x9 the target. Only x9, x11 and x16 change. unsupported: a brk, for the slots not implemented.
std::vector<uint32_t> arm64ec_dispatch_ret();
std::vector<uint32_t> arm64ec_dispatch_call();
std::vector<uint32_t> arm64ec_check_icall(std::span<const std::pair<uint64_t, uint64_t>> native);
std::vector<uint32_t> arm64ec_unsupported();
// A lookup-table target that leaves translated code with ExitReason::returned: the address Runtime::call returns to.
std::vector<uint32_t> return_stub();

}

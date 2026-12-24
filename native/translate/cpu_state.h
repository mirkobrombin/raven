#pragma once

#include <stddef.h>
#include <stdint.h>

namespace raven::translate {

enum Gpr : uint8_t { rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8, r9, r10, r11, r12, r13, r14, r15 };

// Why translated code handed control back to the runtime. The values are part of the code the translator emits.
enum class ExitReason : uint32_t {
	none,
	// rip names code with no translation in the lookup table.
	lookup_miss,
	// A direct branch to rip that the runtime may chain; exit_info is the execute address of the branch to patch.
	chain,
	// The guest returned to the address Runtime::call pushed.
	returned,
	// syscall; rip is the next instruction.
	syscall,
	// int3; rip is the int3, as Windows reports it.
	breakpoint,
	// An instruction the translator has no code for; rip is that instruction.
	unsupported,
	// A native function asked the guest to stop (ExitProcess); exit_info is its code.
	stopped,
	// An instruction that ends in an exception other than a page fault: hlt, ud2, what FaultKind says; rip is that instruction.
	fault,
	// An x87 instruction with an unmasked exception pending; rip is that instruction. The runtime runs it, which finds the #MF (x87.h).
	x87,
	// cpuid or xgetbv, a div or idiv translated code does not finish, or int 0x29; rip is that instruction. The runtime runs it
	// (cpuid.h, divide.h) and goes on after it, or stops (#DE, int 0x29).
	cpuid,
	// A load or store of guest memory faulted (Runtime::Thread::leave_at_fault); rip is its instruction and exit_info the address, which
	// is canonical: at any other x86 raises #GP or #SS, and the reason is fault.
	memory_fault,
};

// What CpuState::exit_info holds after ExitReason::fault.
enum class FaultKind : uint64_t {
	// #UD: ud2, or xgetbv, xsave or xrstor when cpuid does not report them (cpuid.h).
	invalid_opcode,
	// The #GP of an instruction only a kernel may run: hlt.
	privileged_instruction,
	// Any other #GP: an operand that must be aligned and is not (operand_alignment), an address that is not canonical, reserved bits in
	// what ldmxcsr loads, xgetbv of a register other than XCR0, and what xsave and xrstor refuse (xsave.h).
	general_protection,
	// #SS: the same for an address that is not canonical, through RSP or RBP.
	stack,
	// #MF: an x87 instruction found an unmasked exception pending; FSW and FCW in CpuState::x87 say which.
	x87,
	// #DE: div or idiv by zero, or with a quotient that does not fit. x86 raises one exception for both, Windows tells them apart.
	// Nothing has changed, rip is that instruction.
	divide_by_zero,
	divide_overflow,
	// int 0x29 (__fastfail): rip is that instruction and ECX holds the code.
	fast_fail,
};

// The x87 FPU, kept in CpuState only: the x87 core (x87.h) reads and writes it, and translated code does for the loads, stores and
// exchanges it runs itself (BlockTranslator::x87_inline). The order is that of the FXSAVE image's first 32 bytes (with ftw the
// abridged tag byte, top in a reserved one, and mxcsr's place unused: CpuState::mxcsr holds it), but st holds the physical registers
// R0-R7, not ST(0)-ST(7): ST(i) is R((TOP + i) mod 8), TOP being FSW bits 13:11. Each register is the 64-bit significand, then sign and
// exponent in the low 16 bits of the second quadword.
//
// MMX, when it comes, aliases the same registers: MMn is the significand of Rn, and an MMX write sets the exponent field to 0xffff,
// TOP to 0 and every tag valid; emms clears the tags.
struct X87State {
	// Precision control 53 bits, round to nearest, every exception masked: what Windows x64 starts a program with.
	uint16_t fcw = 0x27f;
	uint16_t fsw = 0;
	// Bit n set: Rn holds a value (FXSAVE's abridged tag word).
	uint8_t ftw = 0;
	// TOP once more. FSW is whole, but an instruction writes it with the flags of its rounding: one that took TOP from there to find its
	// registers would wait for the arithmetic of the one before.
	uint8_t top = 0;
	uint16_t fop = 0;
	uint64_t fip = 0;
	uint64_t fdp = 0;
	uint64_t unused = 0;
	alignas(16) uint64_t st[8][2] = {};

	// Sets FSW's ES and B when an exception flag is set that FCW does not mask, and clears them otherwise. Whatever loads FCW or FSW
	// ends with this: the x87 instructions translated code runs itself count on ES.
	void summarize()
	{
		constexpr uint16_t flags = 0x3f, summary = 0x8080;
		fsw = static_cast<uint16_t>((fsw & ~fcw & flags) ? fsw | summary : fsw & ~summary);
	}
	// Loads FSW as a whole, and top with it.
	void load_status(uint16_t value)
	{
		fsw = value;
		top = value >> 11 & 7;
	}
};
static_assert(sizeof(X87State) == 160, "the FXSAVE image's legacy area");

struct LookupEntry {
	uint64_t guest;
	uint64_t host;
};

constexpr unsigned lookup_bits = 12;

// The guest thread as the runtime sees it between runs of translated code. While translated code runs, the registers live in host
// registers (translator.cpp has the mapping) and only the fields below rip mean anything.
struct CpuState {
	uint64_t gpr[16] = {};
	uint64_t rip = 0;
	// NZCV as the host keeps it while translated code runs: N, Z and V are SF, ZF and OF, and C is the inverse of CF, as after SUBS.
	uint64_t nzcv = 0;
	// The last result and the xor of the last two operands of a flag-setting operation: PF is the parity of the low byte of the first,
	// AF bit 4 of the xor of both.
	uint64_t parity_source = 0;
	uint64_t adjust_source = 0;
	uint64_t gs_base = 0;
	uint64_t fs_base = 0;
	uint64_t exit_info = 0;
	// Read by translated code, so that code holds no absolute host address and moves as a blob (ahead-of-time cache).
	uint64_t exit_trampoline = 0;
	LookupEntry *lookup_table = nullptr;
	uint32_t exit_reason = 0;
	uint32_t stop_requested = 0;
	uint64_t host_frame = 0;
	// The code a native function stopped the guest with.
	uint64_t stop_code = 0;
	// The host's FPCR while translated code runs: the enter trampoline keeps it here and the exit trampoline and native thunks put it
	// back.
	uint64_t host_fpcr = 0;
	// MXCSR between runs. While translated code runs, its control bits are FPCR and its exception flags FPSR (translator.cpp maps
	// them); the exit trampoline folds FPSR back. DE stays as it was: Arm reports a denormal input only when it flushes one.
	uint32_t mxcsr = 0x1f80;
	// RFLAGS.DF, 0 or 1: translated code reads and writes it here (cld, std, popfq, pushfq, and rep stos and movs read it).
	uint32_t direction = 0;
	// XMM0-XMM15 between runs, low quadword first. While translated code runs, XMMn is vn; the trampolines store and load all sixteen
	// on every exit and entry, and native thunks store them before the native function runs.
	alignas(16) uint64_t xmm[16][2] = {};
	// The upper halves of YMM0-YMM15 (bits 255:128), low quadword first. They stay here while translated code runs too: an
	// instruction on a YMM register loads and stores them around its NEON pair, a VEX.128 one clears them, a legacy SSE one leaves
	// them alone, so the trampolines and native thunks need not move them.
	alignas(16) uint64_t ymm_high[16][2] = {};
	X87State x87;
	// RFLAGS.AC (bit 18) and ID (bit 21) as popfq left them, the rest zero, for pushfq to give back: code tests for CPUID by toggling
	// ID. Neither changes what translated code does (AC checks alignment only where the OS sets CR0.AM).
	uint64_t rflags_system = 0;
	// Where translated code calls the guest core's entries (guest_core_gate), the same for every thread; here for the reason
	// exit_trampoline is.
	uint64_t x87_gate = 0;
	uint64_t string_compare_gate = 0;
	// The x87 entry itself, for code that saved the registers for several calls (BlockTranslator::region).
	uint64_t x87_core = 0;
	// Where in translated code the guest core was last called from: the return address, for a fault in the core. The gates write it, and
	// the entry at x87_core (guest_core.S, which knows its offset).
	uint64_t core_return = 0;
	// Never written: what translated code rounds an x87 significand with, by FCW's precision control (24 bits, reserved, 53 and 64 bits;
	// the reserved one rounds to 64, as the core does). The significand has its top bit at bit 127 of a 128-bit number and drops the
	// lowest 64 + n bits, n being 40, 0, 11 and 0: half a unit in the last place less one, low and high quadword, then in the high quadword
	// the bits kept and the last of them.
	uint64_t x87_rounding[4][4] = {
		{~uint64_t(0), (uint64_t(1) << 39) - 1, ~uint64_t(0) << 40, uint64_t(1) << 40},
		{~uint64_t(0) >> 1, 0, ~uint64_t(0), 1},
		{~uint64_t(0), (uint64_t(1) << 10) - 1, ~uint64_t(0) << 11, uint64_t(1) << 11},
		{~uint64_t(0) >> 1, 0, ~uint64_t(0), 1},
	};
};

// The general registers of a guest thread where an access of guest memory faulted, as a signal's context or a vCPU has them, and to go on
// with. x18 and sp stay as they were.
struct HostRegisters {
	uint64_t x[31] = {};
	uint64_t pc = 0;
	uint64_t nzcv = 0;
};

namespace state_offset {
constexpr size_t gpr = offsetof(CpuState, gpr);
constexpr size_t rip = offsetof(CpuState, rip);
constexpr size_t nzcv = offsetof(CpuState, nzcv);
constexpr size_t parity_source = offsetof(CpuState, parity_source);
constexpr size_t adjust_source = offsetof(CpuState, adjust_source);
constexpr size_t gs_base = offsetof(CpuState, gs_base);
constexpr size_t fs_base = offsetof(CpuState, fs_base);
constexpr size_t exit_info = offsetof(CpuState, exit_info);
constexpr size_t exit_trampoline = offsetof(CpuState, exit_trampoline);
constexpr size_t lookup_table = offsetof(CpuState, lookup_table);
constexpr size_t exit_reason = offsetof(CpuState, exit_reason);
constexpr size_t stop_requested = offsetof(CpuState, stop_requested);
constexpr size_t host_frame = offsetof(CpuState, host_frame);
constexpr size_t host_fpcr = offsetof(CpuState, host_fpcr);
constexpr size_t mxcsr = offsetof(CpuState, mxcsr);
constexpr size_t direction = offsetof(CpuState, direction);
constexpr size_t rflags_system = offsetof(CpuState, rflags_system);
static_assert(rflags_system % 8 == 0 && rflags_system < 32768, "ldr and str of rflags_system reach it");
constexpr size_t x87_status = offsetof(CpuState, x87) + offsetof(X87State, fsw);
constexpr size_t x87_control = offsetof(CpuState, x87) + offsetof(X87State, fcw);
constexpr size_t x87_top = offsetof(CpuState, x87) + offsetof(X87State, top);
constexpr size_t x87_tags = offsetof(CpuState, x87) + offsetof(X87State, ftw);
constexpr size_t x87_st = offsetof(CpuState, x87) + offsetof(X87State, st);
static_assert(x87_st + 8 < 4096, "ldrb, ldrh and ldr of the x87 state reach it");
constexpr size_t x87_gate = offsetof(CpuState, x87_gate);
constexpr size_t string_compare_gate = offsetof(CpuState, string_compare_gate);
constexpr size_t x87_core = offsetof(CpuState, x87_core);
static_assert(x87_core % 8 == 0 && x87_core < 32768, "ldr of the gates and the entry reaches them");
constexpr size_t core_return = offsetof(CpuState, core_return);
static_assert(core_return == 944, "guest_core.S stores there");
constexpr size_t x87_rounding = offsetof(CpuState, x87_rounding);
static_assert(x87_rounding < 4096, "add of an immediate reaches the table");
constexpr size_t xmm = offsetof(CpuState, xmm);
static_assert(xmm % 16 == 0 && xmm + 224 <= 1008, "ldp and stp of q registers reach the XMM array");
constexpr size_t ymm_high = offsetof(CpuState, ymm_high);
static_assert(ymm_high % 16 == 0 && ymm_high + 240 <= 65520, "ldr and str of a q register reach every upper half");
}

}

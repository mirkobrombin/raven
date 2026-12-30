#include "translator.h"

#include "a64_emitter.h"
#include "cpu_state.h"
#include "x86_decoder.h"
#include "string_compare.h"
#include "xsave.h"
#include "x87.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <utility>

// x64 to AArch64, one basic block at a time.
//
// Registers. The x64 registers stay in host registers for the whole block, following Microsoft's ARM64EC mapping
// (https://learn.microsoft.com/en-us/windows/arm/arm64ec-abi) so that a call between translated and native code needs no shuffling:
// RCX, RDX, R8 and R9 are already the first four AAPCS64 argument registers, and every x64 callee-saved register sits in an AAPCS64
// callee-saved one. Two registers differ from ARM64EC. RSP lives in x28, not sp: x64 code leaves RSP at 8 modulo 16 and the host faults
// on any access through a misaligned sp. RBP lives in x24, not x29: macOS requires x29 to point at a valid frame record at all times.
// Both are among the registers ARM64EC forbids to native code (x13, x14, x23, x24, x28), which leaves them to the emulator.
//
//   rax x8   rcx x0   rdx x1   rbx x27  rsp x28  rbp x24  rsi x25  rdi x26
//   r8  x2   r9  x3   r10 x4   r11 x5   r12 x19  r13 x20  r14 x21  r15 x22
//
// x23 points at the CpuState. x13 and x14 hold the sources of PF and AF. x7 holds the block's last RIP-relative address. x6, x9-x12
// and x15-x17 are scratch. x18 is never touched: it
// belongs to macOS, and translated code has no use for it since gs: and fs: come from CpuState. x29 stays the host's; x30 is scratch, and
// lost in a call of the guest core.
//
// Flags. SF, ZF and OF are N, Z and V. CF is C, but whether as is or inverted depends on the last operation (SUBS leaves C as the
// inverse of a borrow): the translator tracks it per instruction and keeps C inverted at every block boundary, the form compares
// leave. PF and AF are computed only when read, from x13 and x14, which are written only when a later reader may exist. Flags no later
// instruction reads are not computed at all; at the end of a block every flag counts as read.
namespace raven::translate {

namespace {

using a64::Assembler;
using a64::Cond;
using a64::Shift;
namespace simd = a64::simd;

constexpr std::array<uint8_t, 16> host_register = {8, 0, 1, 27, 28, 24, 25, 26, 2, 3, 4, 5, 19, 20, 21, 22};
constexpr uint8_t state_register = 23;
constexpr uint8_t parity_register = 13;
constexpr uint8_t adjust_register = 14;
constexpr uint8_t s0 = 9, s1 = 10, s2 = 11, s3 = 12, s4 = 15, address_register = 16, s5 = 17;
// Holds the last RIP-relative address the block computed, so a loop over one global computes it once.
constexpr uint8_t constant_register = 7;
// XMMn is vn; v16-v31 are scratch.
constexpr uint8_t vs0 = 16, vs1 = 17, vs2 = 18, vs3 = 19;
// For AVX, around the SSE handlers (which use vs0-vs3): upper halves and the merging forms' working copy.
constexpr uint8_t vh0 = 20, vh1 = 21, vh2 = 22, vh3 = 23;
// The low half of a memory operand of 32 bytes until its handler reads it: rcpps and rsqrtps use vh3 too.
constexpr uint8_t vlow = 24;
// Scratch outside s0-s5, for a value kept across code that uses those.
constexpr uint8_t s6 = 6;

// For the length of an x87 run (BlockTranslator::x87_run): TOP at its start, the entry of CpuState::x87_rounding for its precision, the
// bits that send it to the other form, and what its results dropped in rounding.
constexpr uint8_t run_top = 9, run_half_low = 10, run_half_high = 11, run_keep = 12, run_last = 15, run_unusual = 30, run_inexact = 13;

constexpr uint32_t CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048;
constexpr uint32_t all_flags = CF | PF | AF | ZF | SF | OF;

uint32_t condition_flags(uint8_t condition)
{
	switch (condition >> 1) {
	case 0: return OF;
	case 1: return CF;
	case 2: return ZF;
	case 3: return CF | ZF;
	case 4: return SF;
	case 5: return PF;
	case 6: return SF | OF;
	default: return ZF | SF | OF;
	}
}

unsigned shift_count(const Instruction &instruction)
{
	const unsigned mask = instruction.operands[0].size == 8 ? 63 : 31;
	return static_cast<unsigned>(instruction.operands[1].value) & mask;
}

struct FlagEffect {
	uint32_t defines = 0;
	uint32_t uses = 0;
};

FlagEffect flag_effect(const Instruction &instruction)
{
	switch (instruction.mnemonic) {
	case Mnemonic::add: case Mnemonic::sub: case Mnemonic::cmp: case Mnemonic::neg: case Mnemonic::and_: case Mnemonic::or_:
	case Mnemonic::xor_: case Mnemonic::test: case Mnemonic::cmpxchg: case Mnemonic::xadd: case Mnemonic::imul: case Mnemonic::mul:
		return {all_flags, 0};
	case Mnemonic::adc: case Mnemonic::sbb: return {all_flags, CF};
	case Mnemonic::inc: case Mnemonic::dec: return {all_flags & ~CF, 0};
	case Mnemonic::shl: case Mnemonic::shr: case Mnemonic::sar:
		if (instruction.operands[1].kind == OperandKind::imm)
			return {shift_count(instruction) ? all_flags : 0, 0};
		// A count of zero leaves every flag as it was.
		return {0, all_flags};
	case Mnemonic::rol: case Mnemonic::ror: case Mnemonic::rcl: case Mnemonic::rcr: {
		// CF and OF only, the others stay; a count of 0 leaves those two as well, and rcl and rcr read CF.
		const uint32_t uses = instruction.mnemonic == Mnemonic::rcl || instruction.mnemonic == Mnemonic::rcr ? CF : 0;
		if (instruction.operands[1].kind == OperandKind::imm)
			return shift_count(instruction) ? FlagEffect{CF | OF, uses} : FlagEffect{};
		return {0, CF | OF};
	}
	case Mnemonic::jcc: case Mnemonic::setcc: case Mnemonic::cmovcc: return {0, condition_flags(instruction.condition)};
	case Mnemonic::comiss: case Mnemonic::comisd: case Mnemonic::ucomiss: case Mnemonic::ucomisd: case Mnemonic::ptest:
	case Mnemonic::popcnt: case Mnemonic::vtestps: case Mnemonic::vtestpd: case Mnemonic::andn: case Mnemonic::bextr:
	case Mnemonic::blsi: case Mnemonic::blsmsk: case Mnemonic::blsr: case Mnemonic::tzcnt: case Mnemonic::lzcnt: case Mnemonic::bzhi:
		return {all_flags, 0};
	// CF from the bit; ZF stays, OF, SF, AF and PF are undefined.
	case Mnemonic::bt: case Mnemonic::bts: case Mnemonic::btr: case Mnemonic::btc: return {all_flags & ~ZF, 0};
	case Mnemonic::bsf: case Mnemonic::bsr: case Mnemonic::popf: return {all_flags, 0};
	case Mnemonic::pushf: return {0, all_flags};
	// AH holds every flag but OF, which sahf leaves as it was.
	case Mnemonic::sahf: return {all_flags & ~OF, 0};
	case Mnemonic::lahf: return {0, all_flags & ~OF};
	// div and idiv leave the flags undefined but may stop with #DE, which shows those of the instruction before: they read them all.
	case Mnemonic::div: case Mnemonic::idiv: return {0, all_flags};
	// ZF alone.
	case Mnemonic::cmpxchg8b: return {ZF, 0};
	// ZF alone, and like div it may stop, with #GP.
	case Mnemonic::cmpxchg16b: return {ZF, all_flags};
	case Mnemonic::pcmpestri: case Mnemonic::pcmpestrm: case Mnemonic::pcmpistri: case Mnemonic::pcmpistrm: return {all_flags, 0};
	default:
		// An x87 instruction may stop with #MF, as div with #DE; fcmov reads the flags as well, and fcomi redefines them all.
		return x87_supported(instruction) ? FlagEffect{0, all_flags} : FlagEffect{};
	}
}

bool ends_block(Mnemonic mnemonic)
{
	switch (mnemonic) {
	case Mnemonic::jmp: case Mnemonic::jcc: case Mnemonic::call: case Mnemonic::ret: case Mnemonic::int3: case Mnemonic::syscall:
	case Mnemonic::hlt: case Mnemonic::ud2: case Mnemonic::int_:
		return true;
	default: return false;
	}
}

// Whether the translator has code for the instruction; the block ends before any it has not.
bool supported(const Instruction &instruction);

// VEX forms of SSE to SSE4.2. Unary: the destination is not a source (and pshufd, pshufhw, pshuflw, roundps, roundpd, pextr* and
// extractps, whose imm8 follows the one source). Otherwise operands[1] is the VEX.vvvv source the destination starts from and the
// rest are the legacy form's sources.
bool vex_unary(const Instruction &instruction)
{
	switch (instruction.mnemonic) {
	case Mnemonic::pshufd: case Mnemonic::pshufhw: case Mnemonic::pshuflw: case Mnemonic::roundps: case Mnemonic::roundpd:
	case Mnemonic::pextrb: case Mnemonic::pextrw: case Mnemonic::pextrd: case Mnemonic::pextrq: case Mnemonic::extractps:
		return true;
	default: return instruction.count == 2;
	}
}

// The moves of a whole vector out of memory.
bool vector_move(Mnemonic mnemonic)
{
	switch (mnemonic) {
	case Mnemonic::movups: case Mnemonic::movupd: case Mnemonic::movdqu: case Mnemonic::lddqu: case Mnemonic::movaps:
	case Mnemonic::movapd: case Mnemonic::movdqa: case Mnemonic::movntdqa:
		return true;
	default: return false;
	}
}

// The legacy SSE form a VEX one runs as, with target as its destination (and first source, for the merging forms).
Instruction legacy_form(const Instruction &instruction, uint8_t target)
{
	Instruction legacy = instruction;
	legacy.vex = false;
	legacy.vector_size = 16;
	for (Operand &operand : legacy.operands)
		if (operand.kind == OperandKind::xmm || (operand.kind == OperandKind::mem && operand.size == 32))
			operand.size = 16;
	if (!vex_unary(instruction)) {
		legacy.operands = {instruction.operands[0], instruction.operands[2], instruction.operands[3], Operand{}};
		legacy.count = static_cast<uint8_t>(instruction.count - 1);
		for (Operand &operand : legacy.operands)
			if (operand.kind == OperandKind::xmm || (operand.kind == OperandKind::mem && operand.size == 32))
				operand.size = 16;
	}
	if (legacy.operands[0].kind == OperandKind::xmm)
		legacy.operands[0].reg = target;
	return legacy;
}

bool avx_supported(const Instruction &instruction)
{
	const Mnemonic mnemonic = instruction.mnemonic;
	if (mnemonic >= avx_first && mnemonic <= avx_last)
		return true;
	if (mnemonic < sse_first || mnemonic > sse_last)
		return false;
	const Instruction legacy = legacy_form(instruction, instruction.operands[0].reg);
	return supported(legacy);
}

bool supported(const Instruction &instruction)
{
	// cs:, ds:, es: and ss: change nothing in 64-bit mode (compilers pad with cs: nops); fs: and gs: add their base.
	if (instruction.mnemonic == Mnemonic::stos || instruction.mnemonic == Mnemonic::movs)
		return !instruction.repne && instruction.address_size == 8;
	if (instruction.rep || instruction.repne)
		return false;
	if (instruction.vex)
		return avx_supported(instruction);
	const Operand &first = instruction.operands[0];
	const uint8_t size = first.size;
	switch (instruction.mnemonic) {
	// The decoder takes lock only with a memory destination (locked()).
	case Mnemonic::add: case Mnemonic::sub: case Mnemonic::cmp: case Mnemonic::and_: case Mnemonic::or_: case Mnemonic::xor_:
	case Mnemonic::test: case Mnemonic::inc: case Mnemonic::dec: case Mnemonic::neg: case Mnemonic::not_:
		return true;
	case Mnemonic::adc: case Mnemonic::sbb: return true;
	case Mnemonic::rol: case Mnemonic::ror: case Mnemonic::rcl: case Mnemonic::rcr: return !instruction.lock;
	case Mnemonic::mov: case Mnemonic::movzx: case Mnemonic::movsx: case Mnemonic::movsxd: case Mnemonic::lea:
	case Mnemonic::setcc: case Mnemonic::nop: case Mnemonic::cbw: case Mnemonic::cwd: case Mnemonic::leave: case Mnemonic::int3:
	case Mnemonic::syscall: case Mnemonic::hlt: case Mnemonic::ud2: case Mnemonic::jcc: case Mnemonic::jmp: case Mnemonic::call:
	case Mnemonic::ret:
		return !instruction.lock;
	case Mnemonic::cmovcc: return (instruction.condition >> 1) != 5;
	case Mnemonic::push: case Mnemonic::pop: return instruction.operand_size == 8;
	case Mnemonic::xchg: return true;
	case Mnemonic::movq: return !instruction.lock;
	case Mnemonic::movd: case Mnemonic::movups: case Mnemonic::movupd: case Mnemonic::movaps: case Mnemonic::movapd:
	case Mnemonic::movdqa: case Mnemonic::movdqu: case Mnemonic::movntps: case Mnemonic::movntpd: case Mnemonic::movntdq:
	case Mnemonic::movss: case Mnemonic::movsd: case Mnemonic::movlps: case Mnemonic::movlpd: case Mnemonic::movhps:
	case Mnemonic::movhpd: case Mnemonic::movhlps: case Mnemonic::movlhps: case Mnemonic::movmskps: case Mnemonic::movmskpd:
	case Mnemonic::pmovmskb: case Mnemonic::andps: case Mnemonic::andpd: case Mnemonic::andnps: case Mnemonic::andnpd:
	case Mnemonic::orps: case Mnemonic::orpd: case Mnemonic::xorps: case Mnemonic::xorpd: case Mnemonic::pand: case Mnemonic::pandn:
	case Mnemonic::por: case Mnemonic::pxor: case Mnemonic::addps: case Mnemonic::addpd: case Mnemonic::addss: case Mnemonic::addsd:
	case Mnemonic::subps: case Mnemonic::subpd: case Mnemonic::subss: case Mnemonic::subsd: case Mnemonic::mulps: case Mnemonic::mulpd:
	case Mnemonic::mulss: case Mnemonic::mulsd: case Mnemonic::divps: case Mnemonic::divpd: case Mnemonic::divss: case Mnemonic::divsd:
	case Mnemonic::rcpps: case Mnemonic::rsqrtps: case Mnemonic::rcpss: case Mnemonic::rsqrtss: case Mnemonic::maskmovdqu:
	case Mnemonic::sqrtps: case Mnemonic::sqrtpd: case Mnemonic::sqrtss: case Mnemonic::sqrtsd: case Mnemonic::minps:
	case Mnemonic::minpd: case Mnemonic::minss: case Mnemonic::minsd: case Mnemonic::maxps: case Mnemonic::maxpd: case Mnemonic::maxss:
	case Mnemonic::maxsd: case Mnemonic::ldmxcsr: case Mnemonic::stmxcsr: case Mnemonic::cmpps: case Mnemonic::cmppd:
	case Mnemonic::cmpss: case Mnemonic::cmpsd: case Mnemonic::comiss: case Mnemonic::comisd: case Mnemonic::ucomiss:
	case Mnemonic::ucomisd: case Mnemonic::cvtsi2ss: case Mnemonic::cvtsi2sd: case Mnemonic::cvtss2si: case Mnemonic::cvttss2si:
	case Mnemonic::cvtsd2si: case Mnemonic::cvttsd2si: case Mnemonic::cvtss2sd: case Mnemonic::cvtsd2ss: case Mnemonic::cvtdq2ps:
	case Mnemonic::cvtdq2pd: case Mnemonic::cvtps2dq: case Mnemonic::cvttps2dq: case Mnemonic::cvtpd2dq: case Mnemonic::cvttpd2dq:
	case Mnemonic::cvtps2pd: case Mnemonic::cvtpd2ps: case Mnemonic::paddb: case Mnemonic::paddw: case Mnemonic::paddd:
	case Mnemonic::paddq: case Mnemonic::psubb: case Mnemonic::psubw: case Mnemonic::psubd: case Mnemonic::psubq: case Mnemonic::paddsb:
	case Mnemonic::paddsw: case Mnemonic::paddusb: case Mnemonic::paddusw: case Mnemonic::psubsb: case Mnemonic::psubsw:
	case Mnemonic::psubusb: case Mnemonic::psubusw: case Mnemonic::pmullw: case Mnemonic::pmulhw: case Mnemonic::pmulhuw:
	case Mnemonic::pmuludq: case Mnemonic::pmaddwd: case Mnemonic::pcmpeqb: case Mnemonic::pcmpeqw: case Mnemonic::pcmpeqd:
	case Mnemonic::pcmpgtb: case Mnemonic::pcmpgtw: case Mnemonic::pcmpgtd: case Mnemonic::pavgb: case Mnemonic::pavgw:
	case Mnemonic::pminub: case Mnemonic::pmaxub: case Mnemonic::pminsw: case Mnemonic::pmaxsw: case Mnemonic::psadbw:
	case Mnemonic::psllw: case Mnemonic::pslld: case Mnemonic::psllq: case Mnemonic::psrlw: case Mnemonic::psrld: case Mnemonic::psrlq:
	case Mnemonic::psraw: case Mnemonic::psrad: case Mnemonic::psrldq: case Mnemonic::pslldq: case Mnemonic::packsswb:
	case Mnemonic::packssdw: case Mnemonic::packuswb: case Mnemonic::punpcklbw: case Mnemonic::punpcklwd: case Mnemonic::punpckldq:
	case Mnemonic::punpcklqdq: case Mnemonic::punpckhbw: case Mnemonic::punpckhwd: case Mnemonic::punpckhdq: case Mnemonic::punpckhqdq:
	case Mnemonic::unpcklps: case Mnemonic::unpcklpd: case Mnemonic::unpckhps: case Mnemonic::unpckhpd: case Mnemonic::pshufd:
	case Mnemonic::pshuflw: case Mnemonic::pshufhw: case Mnemonic::shufps: case Mnemonic::shufpd:
	case Mnemonic::addsubps: case Mnemonic::addsubpd: case Mnemonic::haddps: case Mnemonic::haddpd: case Mnemonic::hsubps:
	case Mnemonic::hsubpd: case Mnemonic::movddup: case Mnemonic::movsldup: case Mnemonic::movshdup: case Mnemonic::lddqu:
	case Mnemonic::pshufb: case Mnemonic::phaddw: case Mnemonic::phaddd: case Mnemonic::phaddsw: case Mnemonic::pmaddubsw:
	case Mnemonic::phsubw: case Mnemonic::phsubd: case Mnemonic::phsubsw: case Mnemonic::psignb: case Mnemonic::psignw:
	case Mnemonic::psignd: case Mnemonic::pmulhrsw: case Mnemonic::pabsb: case Mnemonic::pabsw: case Mnemonic::pabsd:
	case Mnemonic::palignr:
	case Mnemonic::pblendvb: case Mnemonic::blendvps: case Mnemonic::blendvpd: case Mnemonic::ptest: case Mnemonic::pmovsxbw:
	case Mnemonic::pmovsxbd: case Mnemonic::pmovsxbq: case Mnemonic::pmovsxwd: case Mnemonic::pmovsxwq: case Mnemonic::pmovsxdq:
	case Mnemonic::pmovzxbw: case Mnemonic::pmovzxbd: case Mnemonic::pmovzxbq: case Mnemonic::pmovzxwd: case Mnemonic::pmovzxwq:
	case Mnemonic::pmovzxdq: case Mnemonic::pmuldq: case Mnemonic::pcmpeqq: case Mnemonic::movntdqa: case Mnemonic::packusdw:
	case Mnemonic::pminsb: case Mnemonic::pminsd: case Mnemonic::pminuw: case Mnemonic::pminud: case Mnemonic::pmaxsb:
	case Mnemonic::pmaxsd: case Mnemonic::pmaxuw: case Mnemonic::pmaxud: case Mnemonic::pmulld: case Mnemonic::phminposuw:
	case Mnemonic::roundps: case Mnemonic::roundpd: case Mnemonic::roundss: case Mnemonic::roundsd: case Mnemonic::blendps:
	case Mnemonic::blendpd: case Mnemonic::pblendw: case Mnemonic::pextrb: case Mnemonic::pextrw: case Mnemonic::pextrd:
	case Mnemonic::pextrq: case Mnemonic::extractps: case Mnemonic::pinsrb: case Mnemonic::pinsrw: case Mnemonic::pinsrd:
	case Mnemonic::pinsrq: case Mnemonic::insertps: case Mnemonic::dpps: case Mnemonic::dppd: case Mnemonic::mpsadbw:
	case Mnemonic::andn: case Mnemonic::bextr: case Mnemonic::blsi: case Mnemonic::blsmsk: case Mnemonic::blsr: case Mnemonic::bzhi:
	case Mnemonic::mulx: case Mnemonic::pdep: case Mnemonic::pext: case Mnemonic::rorx: case Mnemonic::sarx: case Mnemonic::shlx:
	case Mnemonic::shrx:
		return true;
	// The 16-bit forms are not translated.
	case Mnemonic::tzcnt: case Mnemonic::lzcnt: return instruction.operand_size >= 4;
	case Mnemonic::pcmpgtq: case Mnemonic::crc32: case Mnemonic::popcnt:
		return !instruction.lock;
	case Mnemonic::cmpxchg: case Mnemonic::xadd: return first.kind == OperandKind::mem;
	case Mnemonic::cmpxchg8b: case Mnemonic::cmpxchg16b: return true;
	case Mnemonic::imul: return !instruction.lock && (instruction.count == 1 || size >= 4);
	case Mnemonic::mul: case Mnemonic::div: case Mnemonic::idiv: return !instruction.lock;
	case Mnemonic::bt: return !instruction.lock;
	case Mnemonic::bsf: case Mnemonic::bsr: case Mnemonic::pause: case Mnemonic::cld: case Mnemonic::std_: case Mnemonic::pushf:
	case Mnemonic::popf: case Mnemonic::sahf: case Mnemonic::lahf: case Mnemonic::prefetch: case Mnemonic::prefetchw:
	case Mnemonic::prefetchwt1:
		return !instruction.lock;
	case Mnemonic::bts: case Mnemonic::btr: case Mnemonic::btc: return !instruction.lock || first.kind == OperandKind::mem;
	// int 0x29 is __fastfail; other vectors are system calls of other systems.
	case Mnemonic::int_: return !instruction.lock && first.value == 0x29;
	case Mnemonic::shl: case Mnemonic::shr: case Mnemonic::sar:
		// Narrow shifts only by a count inside their width: beyond it CF is undefined and the result needs its own code.
		return size >= 4 || instruction.operands[1].kind != OperandKind::imm || shift_count(instruction) < size * 8u;
	default: return false;
	}
}

// MXCSR and the Arm floating-point registers. FPCR: RC to RMode (x86's 01, toward -inf, is Arm's 10, and 10 is 01), FZ to FZ, DAZ to
// FIZ, and AH (FEAT_AFP), with which NaN propagation, min and max and the default NaN follow x86 instead of Arm. FPSR: IE, ZE, OE, UE
// and PE are IOC, DZC, OFC, UFC and IXC.
void fpcr_from_mxcsr(Assembler &a, uint8_t fpcr, uint8_t mxcsr, uint8_t scratch)
{
	a.mov_imm(fpcr, 2, false);
	a.ubfx(scratch, mxcsr, 13, 1, false);
	a.bfi(fpcr, scratch, 23, 1, false);
	a.ubfx(scratch, mxcsr, 14, 1, false);
	a.bfi(fpcr, scratch, 22, 1, false);
	a.ubfx(scratch, mxcsr, 15, 1, false);
	a.bfi(fpcr, scratch, 24, 1, false);
	a.ubfx(scratch, mxcsr, 6, 1, false);
	a.bfi(fpcr, scratch, 0, 1, false);
}

void fpsr_from_mxcsr(Assembler &a, uint8_t fpsr, uint8_t mxcsr, uint8_t scratch)
{
	a.and_imm(fpsr, mxcsr, 1, false);
	a.ubfx(scratch, mxcsr, 2, 4, false);
	a.bfi(fpsr, scratch, 1, 4, false);
}

// The flags of mxcsr from fpsr; DE and the control bits stay.
void mxcsr_flags_from_fpsr(Assembler &a, uint8_t mxcsr, uint8_t fpsr, uint8_t scratch)
{
	a.bfi(mxcsr, fpsr, 0, 1, false);
	a.ubfx(scratch, fpsr, 1, 4, false);
	a.bfi(mxcsr, scratch, 2, 4, false);
}

// FPCR and FPSR from CpuState::mxcsr.
void load_mxcsr(Assembler &a, uint8_t t0, uint8_t t1, uint8_t t2)
{
	a.ldr(t0, state_register, state_offset::mxcsr, 4);
	fpcr_from_mxcsr(a, t1, t0, t2);
	a.msr_fpcr(t1);
	fpsr_from_mxcsr(a, t1, t0, t2);
	a.msr_fpsr(t1);
}

// FPSR's flags into CpuState::mxcsr.
void store_mxcsr_flags(Assembler &a, uint8_t t0, uint8_t t1, uint8_t t2)
{
	a.ldr(t0, state_register, state_offset::mxcsr, 4);
	a.mrs_fpsr(t1);
	mxcsr_flags_from_fpsr(a, t0, t1, t2);
	a.str(t0, state_register, state_offset::mxcsr, 4);
}

void store_vectors(Assembler &a, uint8_t first = 0)
{
	for (uint8_t reg = first; reg < 16; reg += 2)
		a.stp_q(reg, uint8_t(reg + 1), state_register, static_cast<int16_t>(state_offset::xmm + 16 * reg));
}

void load_vectors(Assembler &a, uint8_t first = 0)
{
	for (uint8_t reg = first; reg < 16; reg += 2)
		a.ldp_q(reg, uint8_t(reg + 1), state_register, static_cast<int16_t>(state_offset::xmm + 16 * reg));
}

struct Address {
	uint8_t base;
	int64_t offset;
};

// Whether a block goes on through the instruction.
bool in_block(const Instruction &instruction)
{
#if RAVEN_X87_DOUBLES
	// x87_measure times and counts the runtime's own core, which takes the x87 instructions a block ends before.
	return supported(instruction) || string_compare_supported(instruction);
#else
	return supported(instruction) || string_compare_supported(instruction) || x87_supported(instruction);
#endif
}

bool fits_offset(int64_t offset, unsigned size)
{
	if (offset >= -256 && offset < 256)
		return true;
	return offset >= 0 && (offset % size) == 0 && offset / size < 4096;
}

// The x87 instructions x87_inline runs, all but the operands it leaves to the core. A store of 32 or 64 bits rounds, which is the core's.
bool x87_moves(const Instruction &instruction)
{
	const Operand &operand = instruction.operands[0];
	switch (instruction.mnemonic) {
	case Mnemonic::fld: case Mnemonic::fld1: case Mnemonic::fldz: case Mnemonic::fxch: return true;
	case Mnemonic::fst: case Mnemonic::fstp: return operand.kind != OperandKind::mem || operand.size == 10;
	default: return false;
	}
}

bool x87_calls_core(const Instruction &instruction)
{
	return x87_supported(instruction) && !x87_moves(instruction);
}

// The last instruction that calls the x87 core among the x87 instructions from first on, itself one that does.
size_t last_core_call(std::span<const Instruction> instructions, size_t first)
{
	size_t last = first;
	for (size_t i = first + 1; i < instructions.size() && x87_supported(instructions[i]); ++i)
		if (x87_calls_core(instructions[i]))
			last = i;
	return last;
}

// Consecutive x87 instructions with the registers they use in host registers (BlockTranslator::x87_run). A register is named by its
// distance from TOP at the start, modulo 8 (a slot), so the code holds for every TOP. Instructions that only move values, fxch and the
// copies of a register, leave nothing but another slot for a value.
struct X87Run {
	enum class Action : uint8_t { enter, check, load, constant, change_sign, clear_sign, add, multiply, store };
	struct Value {
		// The slot whose contents before the run these are, or -1.
		int slot = -1;
		bool entered = false;
		// Normal as far as the code goes on (x87_run); zero for certain.
		bool normal = false;
		bool zero = false;
		size_t last_step = 0;
		// Host registers: the significand, and the exponent with the sign in bit 63.
		uint8_t significand = 0;
		uint8_t exponent = 0;
	};
	struct Step {
		Action action;
		size_t instruction;
		int result = -1;
		int first = -1;
		int second = -1;
		bool negate_first = false;
		bool negate_second = false;
		uint8_t scratch[3] = {};
	};
	size_t length = 0;
	unsigned arithmetic = 0;
	// The last instruction rounds, and C1 says which way.
	bool rounds_last = false;
	// The last instruction is a store: nothing can follow it, as the run could not start again from its first instruction.
	bool stores = false;
	std::vector<Value> values;
	std::vector<Step> steps;
	// Slots by bit: full and empty ones the run counts on at its start, those it knows to be full and empty at its end.
	uint8_t needs_full = 0, needs_empty = 0, full = 0, empty = 0;
	// The value in each slot, -1 for one the run does not touch, and TOP's distance from the start.
	std::array<int, 8> contents = {-1, -1, -1, -1, -1, -1, -1, -1};
	unsigned top = 0;
	// Host registers taken, by number.
	uint32_t taken = 0;

	Value &at(int value) { return values[static_cast<size_t>(value)]; }
	const Value &at(int value) const { return values[static_cast<size_t>(value)]; }
	int make(Value value)
	{
		values.push_back(value);
		return static_cast<int>(values.size() - 1);
	}
	bool readable(unsigned i) const { return !(empty >> ((top + i) & 7) & 1); }
	bool pushable() const { return !(full >> ((top + 7) & 7) & 1); }
	int read(unsigned i)
	{
		const unsigned slot = (top + i) & 7;
		if (!(full >> slot & 1))
			needs_full |= uint8_t(1u << slot);
		full |= uint8_t(1u << slot);
		if (contents[slot] < 0)
			contents[slot] = make({static_cast<int>(slot)});
		return contents[slot];
	}
	void write(unsigned i, int value)
	{
		const unsigned slot = (top + i) & 7;
		full |= uint8_t(1u << slot);
		empty &= uint8_t(~(1u << slot));
		contents[slot] = value;
	}
	void push(int value)
	{
		top = (top + 7) & 7;
		if (!(empty >> top & 1))
			needs_empty |= uint8_t(1u << top);
		write(0, value);
	}
	void pop()
	{
		full &= uint8_t(~(1u << top));
		empty |= uint8_t(1u << top);
		top = (top + 1) & 7;
	}
	// A value about to be used, from CpuState if it is still there, and tested when it must be normal.
	void use(size_t instruction, int value, bool normal)
	{
		if (at(value).slot >= 0 && !at(value).entered) {
			steps.push_back({Action::enter, instruction, value});
			at(value).entered = true;
		}
		if (normal && !at(value).normal) {
			steps.push_back({Action::check, instruction, value});
			at(value).normal = true;
		}
	}
	bool add(const Instruction &instruction, size_t index);
	void finish();
	bool allocate(uint32_t free);
};

// Adds an instruction to the run; false when it is not one for a run, which at most asks more of the state at the start then.
bool X87Run::add(const Instruction &instruction, size_t index)
{
	if (stores)
		return false;
	const Operand &operand = instruction.operands[0];
	const bool memory = operand.kind == OperandKind::mem;
	const bool one = instruction.count == 1 && operand.kind == OperandKind::st;
	// st alone is ST(0).
	const auto index_of = [](const Operand &st) { return st.reg == no_register ? 0u : st.reg; };
	bool first_negative = false, second_negative = false, pops = false, multiplies = false;
	switch (instruction.mnemonic) {
	case Mnemonic::fld:
		// ST(7) is the register the push takes: full, it cannot be.
		if (!pushable() || (!memory && (!one || index_of(operand) == 7 || !readable(index_of(operand)))))
			return false;
		if (memory) {
			const int value = make({-1, false, operand.size != 10});
			steps.push_back({Action::load, index, value});
			push(value);
		} else
			push(read(index_of(operand)));
		break;
	case Mnemonic::fld1: case Mnemonic::fldz: {
		if (!pushable())
			return false;
		const bool zero = instruction.mnemonic == Mnemonic::fldz;
		const int value = make({-1, false, !zero, zero});
		steps.push_back({Action::constant, index, value});
		push(value);
		break;
	}
	case Mnemonic::fxch: {
		if (!one || !readable(0) || !readable(index_of(operand)))
			return false;
		const int top_value = read(0), other = read(index_of(operand));
		write(0, other);
		write(index_of(operand), top_value);
		break;
	}
	case Mnemonic::fst: case Mnemonic::fstp:
		if ((!one && !memory) || !readable(0))
			return false;
		if (memory) {
			const int value = read(0);
			const bool rounds = operand.size != 10;
			if (rounds && at(value).zero)
				return false;
			use(index, value, rounds);
			Step step{Action::store, index};
			step.first = value;
			steps.push_back(step);
			if (instruction.mnemonic == Mnemonic::fstp)
				pop();
			arithmetic += rounds;
			stores = true;
			rounds_last = rounds;
			++length;
			return true;
		}
		write(index_of(operand), read(0));
		if (instruction.mnemonic == Mnemonic::fstp)
			pop();
		break;
	case Mnemonic::fchs: case Mnemonic::fabs: {
		if (!readable(0))
			return false;
		const int from = read(0);
		use(index, from, false);
		const int value = make({-1, false, at(from).normal, at(from).zero});
		steps.push_back({instruction.mnemonic == Mnemonic::fchs ? Action::change_sign : Action::clear_sign, index, value, from});
		write(0, value);
		break;
	}
	case Mnemonic::faddp: pops = true; [[fallthrough]];
	case Mnemonic::fadd: goto arithmetic;
	case Mnemonic::fsubp: pops = true; [[fallthrough]];
	case Mnemonic::fsub: second_negative = true; goto arithmetic;
	case Mnemonic::fsubrp: pops = true; [[fallthrough]];
	case Mnemonic::fsubr: first_negative = true; goto arithmetic;
	case Mnemonic::fmulp: pops = true; [[fallthrough]];
	case Mnemonic::fmul: multiplies = true; goto arithmetic;
	arithmetic: {
		// As short_arithmetic takes the operands (x87.cpp).
		if (!memory && instruction.operands[1].kind != OperandKind::st)
			return false;
		const unsigned target = memory ? 0 : index_of(operand), source = memory ? 0 : index_of(instruction.operands[1]);
		if (!readable(target) || !readable(source))
			return false;
		// Read before anything else: a slot known to hold zero gives no normal operand.
		const int first = read(target);
		int second = memory ? -1 : read(source);
		if (at(first).zero || (second >= 0 && at(second).zero))
			return false;
		if (memory) {
			second = make({-1, false, true});
			steps.push_back({Action::load, index, second});
		}
		use(index, first, true);
		use(index, second, true);
		const int value = make({-1, false, true});
		steps.push_back({multiplies ? Action::multiply : Action::add, index, value, first, second, first_negative, second_negative});
		write(target, value);
		if (pops)
			pop();
		++arithmetic;
		rounds_last = true;
		++length;
		return true;
	}
	default: return false;
	}
	rounds_last = false;
	++length;
	return true;
}

// Values that end in another slot than they came from are read from CpuState before any is written there.
void X87Run::finish()
{
	for (unsigned slot = 0; slot < 8; ++slot)
		if (contents[slot] >= 0 && at(contents[slot]).slot != static_cast<int>(slot))
			use(0, contents[slot], false);
	for (size_t i = 0; i < steps.size(); ++i)
		for (const int value : {steps[i].result, steps[i].first, steps[i].second})
			if (value >= 0)
				at(value).last_step = steps[i].action == Action::store ? steps.size() : i;
	for (unsigned slot = 0; slot < 8; ++slot)
		if (contents[slot] >= 0 && at(contents[slot]).slot != static_cast<int>(slot))
			at(contents[slot]).last_step = steps.size();
}

// Host registers for the run's constants and values, free holding those it may take; false when they are not enough.
bool X87Run::allocate(uint32_t free)
{
	taken = 0;
	bool enough = true;
	const auto take = [&]() -> uint8_t {
		if (!free) {
			enough = false;
			return a64::zr;
		}
		const uint8_t reg = static_cast<uint8_t>(__builtin_ctz(free));
		free &= free - 1;
		taken |= 1u << reg;
		return reg;
	};
	const auto release = [&](uint8_t reg) { free |= 1u << reg; };
	for (size_t i = 0; i < steps.size() && enough; ++i) {
		Step &step = steps[i];
		if (step.action == Action::check) {
			if (at(step.result).last_step == i) {
				release(at(step.result).significand);
				release(at(step.result).exponent);
			}
			continue;
		}
		// What goes to memory is written there at the run's end.
		if (step.action == Action::store) {
			step.scratch[0] = take();
			continue;
		}
		const bool arithmetic_step = step.action == Action::add || step.action == Action::multiply;
		if (step.action == Action::add)
			for (uint8_t &reg : step.scratch)
				reg = take();
		const auto operands_end = [&] {
			for (const int value : {step.first, step.second == step.first ? -1 : step.second})
				if (value >= 0 && at(value).last_step == i) {
					release(at(value).significand);
					release(at(value).exponent);
				}
		};
		// Arithmetic writes its result's registers after its last look at the operands'.
		if (arithmetic_step)
			operands_end();
		Value &value = at(step.result);
		value.significand = take();
		value.exponent = take();
		if (!arithmetic_step)
			operands_end();
		if (step.action == Action::add)
			for (const uint8_t reg : step.scratch)
				release(reg);
		if (value.last_step == i) {
			release(value.significand);
			release(value.exponent);
		}
	}
	return enough;
}

// The guest registers whose host registers the guest core may change (AAPCS64).
bool core_may_change(uint8_t reg)
{
	return host_register[reg] < 18;
}

// Around calls of the guest core: the general registers and the flags, C as the inverse of CF, into CpuState, and those the core may
// change back (RAX, RCX, RDX, R8-R11 and the flags), and sp on the stack below host_frame and back. The core gives the other registers
// back itself, but a fault in it finds them only in CpuState. What else the core may change is scratch between two instructions, but
// for constant_register, which callers count as lost. Neither touches s0.
void save_for_core(Assembler &a)
{
	constexpr int16_t gpr = state_offset::gpr;
	static_assert(state_offset::parity_source == state_offset::nzcv + 8 && state_offset::adjust_source == state_offset::nzcv + 16);
	for (uint8_t reg = 0; reg < 16; reg += 2)
		a.stp(host_register[reg], host_register[reg + 1], state_register, static_cast<int16_t>(gpr + 8 * reg));
	a.mrs_nzcv(s1);
	a.stp(s1, parity_register, state_register, int16_t(state_offset::nzcv));
	a.str(adjust_register, state_register, state_offset::adjust_source, 8);
	a.mov_sp(s2, a64::sp);
	a.ldr(s3, state_register, state_offset::host_frame, 8);
	a.mov_sp(a64::sp, s3);
	// x30: the gate's return address.
	a.stp_pre(s2, 30, a64::sp, -16);
}

void restore_after_core(Assembler &a)
{
	constexpr int16_t gpr = state_offset::gpr;
	a.ldp_post(s2, 30, a64::sp, 16);
	a.mov_sp(a64::sp, s2);
	a.ldp(s1, parity_register, state_register, int16_t(state_offset::nzcv));
	a.ldr(adjust_register, state_register, state_offset::adjust_source, 8);
	a.msr_nzcv(s1);
	a.ldp(host_register[rax], host_register[rcx], state_register, gpr);
	a.ldr(host_register[rdx], state_register, gpr + 8 * rdx, 8);
	a.ldp(host_register[r8], host_register[r9], state_register, gpr + 8 * r8);
	a.ldp(host_register[r10], host_register[r11], state_register, gpr + 8 * r10);
}

class BlockTranslator {
public:
	BlockTranslator(const TranslatorOptions &options, TranslationStats &stats) : options(options), stats(stats) {}

	TranslatedBlock run(std::span<const uint8_t> code, uint64_t address);

private:
	const TranslatorOptions &options;
	TranslationStats &stats;
	Assembler a;
	TranslatedBlock block;
	// Whether host C holds the inverse of CF. A change of it is marked, for the origins of the words after.
	class CarryForm {
	public:
		explicit CarryForm(BlockTranslator &translator) : translator(translator) {}
		CarryForm(const CarryForm &) = delete;
		operator bool() const { return inverted; }
		CarryForm &operator=(bool value)
		{
			const bool changed = inverted != value;
			inverted = value;
			if (changed)
				translator.mark(translator.here());
			return *this;
		}

	private:
		BlockTranslator &translator;
		bool inverted = true;
	};
	CarryForm carry_inverted{*this};
	// The cmp predicates: 0-7 for legacy SSE, 0-31 for VEX (avx() widens it while it runs the SSE handlers).
	unsigned compare_predicates = 7;
	const Instruction *current = nullptr;
	uint64_t next_address = 0;
	uint32_t live_after = all_flags;
	bool constant_valid = false;
	uint64_t constant_value = 0;
	// Set by address(): the access goes to a constant address, whose alignment the translator knows.
	bool constant_address = false;
	uint64_t constant_address_value = 0;
	// What the current instruction's memory operand must be a multiple of (operand_alignment), until its first access checks it.
	unsigned alignment = 0;
	// What earlier checks in the block say of a general register the block has not written since: plus offset, it is a multiple of
	// multiple. The accesses after one with the same base mostly need no check of their own.
	struct Aligned {
		unsigned multiple = 0;
		uint32_t offset = 0;
	};
	std::array<Aligned, 16> aligned{};
	void forget_written(const Instruction &instruction);

	// The words from word on, up to the next mark, are the current instruction's, with the guest's registers where state says
	// (TranslatedBlock::origins). restart is a label: where the fast form of an x87 run gives up.
	struct Mark {
		size_t word;
		uint32_t guest;
		Origin::State state;
		bool write;
		Assembler::Label restart;
	};
	std::vector<Mark> marks;
	// Set while a run's fast form emits its accesses of guest memory.
	std::optional<Assembler::Label> restart;
	// What the current instruction's words are now. Out-of-line code takes it along from where it leaves the line, for its own mark.
	Mark here() const;
	void mark(Mark at);
	void encode_origins();

	struct PendingExit {
		Assembler::Label stub;
		Assembler::Label site;
		uint64_t target;
		size_t word;
		Mark origin;
	};
	std::vector<PendingExit> pending;
	// Out-of-line code for an ordered access whose address is not aligned: LDAPR and STLR fault on those, x86 does not.
	struct Unaligned {
		Assembler::Label start;
		Assembler::Label back;
		uint8_t reg;
		uint8_t base;
		unsigned size;
		bool store;
		Mark origin;
	};
	std::vector<Unaligned> unaligned;
	// Out-of-line exits to the runtime, which runs the instruction at rip: a division the inline code does not finish (a dividend wider
	// than 64 bits, a zero divisor, a quotient that may not fit; ExitReason::cpuid), or an x87 instruction with an exception pending
	// (ExitReason::x87). ExitReason::fault stops there: #GP for an operand that is not aligned. invert: C must be inverted first.
	struct RuntimeExit {
		Assembler::Label start;
		uint64_t rip;
		bool invert;
		// Within a region: the registers come back from CpuState first.
		bool region;
		ExitReason reason;
		Mark origin;
	};
	std::vector<RuntimeExit> runtime_exits;
	// Out-of-line calls of the x87 core for an instruction the inline code leaves to it (x87_inline), and back. base holds the memory
	// operand's address, zr when there is none; fault is where a pending exception goes.
	struct CoreCall {
		Assembler::Label start;
		Assembler::Label back;
		Assembler::Label fault;
		uint64_t operation;
		uint8_t base;
		bool region;
		// constant_register's value to put back, when the block counts on it.
		bool constant;
		uint64_t constant_value;
		Mark origin;
	};
	std::vector<CoreCall> core_calls;
	// Within a region: consecutive x87 instructions from the first that calls the core to the last, when there are several. What the
	// core may change is saved once before them and comes back after them (save_for_core, restore_after_core); in between it is in
	// CpuState alone, where the core finds and changes it, and sp is the host's.
	bool region = false;
	// A branch to a new runtime exit for the current instruction.
	Assembler::Label runtime_exit(ExitReason reason = ExitReason::cpuid);

	void translate(const Instruction &instruction);
	bool flags_wanted(uint32_t flags) const { return (live_after & flags) != 0; }

	// Operands.
	Address address(const Operand &memory, bool plain_base);
	void effective_address(uint8_t target, const Operand &memory, bool is64);
	// Before the instruction's first access, to memory, whose address is at: #GP when alignment asks for more. Uses s5.
	void check_alignment(const Operand &memory, const Address &at);
	bool ordered(const Operand &memory) const;
	void load_memory(uint8_t target, const Operand &memory, unsigned size);
	void store_memory(uint8_t source, const Operand &memory, unsigned size);
	// The operand's value, zero-extended, in target (or, for a register of 4 or 8 bytes, the register itself when allowed).
	uint8_t read(const Operand &operand, uint8_t target, bool may_alias = true);
	void write(const Operand &operand, uint8_t source);
	void read_signed(const Operand &operand, uint8_t target, unsigned to_size);

	// Flags.
	void normalize_carry();
	Cond condition(uint8_t condition);

	// Instructions.
	void arithmetic(const Instruction &instruction);
	void unary(const Instruction &instruction);
	void shift(const Instruction &instruction);
	void narrow_shift_by_cl(const Instruction &instruction);
	void rotate(const Instruction &instruction);
	void rotate_carry(const Instruction &instruction);
	void multiply(const Instruction &instruction);
	void multiply_wide(const Instruction &instruction);
	void divide(const Instruction &instruction);
	void bit_test(const Instruction &instruction);
	void locked(const Instruction &instruction);
	void bit_scan(const Instruction &instruction);
	// CF, PF, AF, ZF and SF from the lazy form into s0, at their places in RFLAGS; s1 is scratch.
	void status_flags();
	void flags_to_stack();
	void flags_from_stack();
	void flags_to_ah();
	void flags_from_ah();
	void string(const Instruction &instruction);
	// Branches to split when the size bytes at base cross a 16-byte boundary, where an LSE atomic faults (FEAT_LSE2 covers unaligned
	// accesses inside 16 bytes only). NZCV is left alone. split_exit binds split to an exit to the runtime at the instruction, which
	// runs it with every other guest thread stopped (locked.h), as x86 locks the bus for a split lock.
	void branch_if_split(uint8_t base, unsigned size, Assembler::Label split);
	void split_exit(Assembler::Label split);
	// Set by locked(): the register holding the old value of the memory operand, which arithmetic() and unary() then take as the
	// destination's value, computing the result and flags without writing it (the atomic did).
	uint8_t locked_old = a64::zr;
	// A byte at [base] into or from reg, ordered as memory says.
	void byte_access(uint8_t reg, uint8_t base, bool store, const Operand &memory);
	void exchange(const Instruction &instruction);
	void exchange_double(const Instruction &instruction);
	void exchange_pair(const Instruction &instruction);
	void push_value(uint8_t value);
	void pop_value(uint8_t target);
	// The 8 bytes of the stack at [base], ordered as accesses through RSP are.
	void load_stack(uint8_t target, uint8_t base);

	// SSE: XMMn is vn.
	void load_vector(uint8_t target, const Operand &memory, unsigned size);
	void store_vector(uint8_t source, const Operand &memory, unsigned size);
	// An XMM operand's register, or the register its memory was loaded into (scratch).
	uint8_t vector_source(const Operand &operand, uint8_t scratch);
	void sse_move(const Instruction &instruction);
	void sse_mask(const Instruction &instruction);
	void sse_logic(const Instruction &instruction);
	void sse_arithmetic(const Instruction &instruction);
	void sse_compare(const Instruction &instruction);
	void sse_reciprocal(const Instruction &instruction);
	void bmi(const Instruction &instruction);
	void sse_ordered_compare(const Instruction &instruction);
	// Element 0 of source (a double or a single) to a signed integer of size bytes in result (s0), truncated or rounded as MXCSR says.
	void convert_to_integer(uint8_t source, bool doubles, bool truncate, unsigned size);
	void sse_convert(const Instruction &instruction);
	void sse_integer(const Instruction &instruction);
	void sse_shift(const Instruction &instruction);
	void sse_shuffle(const Instruction &instruction);
	void sse3(const Instruction &instruction);
	void ssse3(const Instruction &instruction);
	void sse41(const Instruction &instruction);

	// AVX: the low 128 bits of YMMn are vn, the upper halves stay in CpuState::ymm_high (v20-v23 hold them while an instruction
	// works on them; the SSE handlers use v16-v19).
	void load_high(uint8_t target, uint8_t ymm) { a.ldr_v(target, state_register, int64_t(state_offset::ymm_high + 16 * ymm), 16); }
	void store_high(uint8_t source, uint8_t ymm) { a.str_v(source, state_register, int64_t(state_offset::ymm_high + 16 * ymm), 16); }
	void clear_high(uint8_t ymm);
	// The upper half of an operand of 32 bytes into target: from CpuState for a register, from 16 bytes further on for memory.
	uint8_t high_source(const Operand &operand, uint8_t target);
	// Both halves of a memory operand of 32 bytes, the low one first: then the address of a fault is the first byte that faults, as
	// on x86.
	void load_halves(const Operand &memory, uint8_t low, uint8_t high);
	void avx(const Instruction &instruction);
	void avx_mask(const Instruction &instruction);
	void avx_test(const Instruction &instruction);
	void avx_permute(const Instruction &instruction);
	void avx_masked(const Instruction &instruction);
	void avx_convert(const Instruction &instruction);
	void avx_cross(const Instruction &instruction);
	void avx_gather(const Instruction &instruction);
	void avx_variable_shift(const Instruction &instruction);
	void test_flags();
	// Calls the guest core's entry behind the gate at gate_offset in CpuState, with the operation's bytes and the address of memory
	// (none: not used); the result is in s0.
	void call_guest_core(size_t gate_offset, const void *operation, const Operand *memory);
	void x87(const Instruction &instruction);
	// Loads, stores and exchanges between memory and the x87 registers in CpuState (x87_moves), without the core.
	void x87_inline(const Instruction &instruction, uint64_t operation);
	// Within a region: a call of the core itself, base holding the memory operand's address, zr when there is none.
	void x87_region_call(uint64_t operation, uint8_t base, Assembler::Label fault);
	void probe_store(uint8_t base, unsigned size);
	void probe_vector_store(uint8_t base, unsigned size);
	void x87_memory(uint8_t reg, uint8_t base, unsigned offset, unsigned size, bool store, bool order);
	// The run at first that is worth a fast form, of length 0 when there is none.
	X87Run plan_x87_run(std::span<const Instruction> instructions, size_t first, size_t most = SIZE_MAX) const;
	bool x87_run(std::span<const Instruction> instructions, size_t first, X87Run &run, Assembler::Label slow, Assembler::Label done);
	void x87_in_range(uint8_t exponent);
	void x87_narrow(uint8_t into, const X87Run::Value &value, unsigned size, Assembler::Label back);
	void x87_arithmetic(const X87Run &run, const X87Run::Step &step, bool last);
	void string_compare(const Instruction &instruction);
	void avx_lanes(const Instruction &instruction);
	void avx_fma(const Instruction &instruction);

	// Exits.
	void exit_with(ExitReason reason, uint64_t rip);
	void exit_to(uint64_t target);
	void exit_indirect();
	void finish_exits();
	void ordered_access(uint8_t reg, uint8_t base, unsigned size, bool store);
};

BlockTranslator::Mark BlockTranslator::here() const
{
	const uint64_t start = next_address - (current ? current->length : 0);
	const Origin::State state = restart ? Origin::State::fast_x87 : region ? Origin::State::saved :
		carry_inverted ? Origin::State::inverted_carry : Origin::State::carry;
	return {a.size(), static_cast<uint32_t>(start - block.guest_start), state, current && writes_memory(*current),
		restart.value_or(Assembler::Label{})};
}

void BlockTranslator::mark(Mark at)
{
	at.word = a.size();
	if (!marks.empty() && marks.back().word == at.word)
		marks.pop_back();
	marks.push_back(at);
}

void BlockTranslator::encode_origins()
{
	std::vector<uint8_t> &bytes = block.origins;
	const auto put = [&](uint64_t value) {
		for (; value >= 0x80; value >>= 7)
			bytes.push_back(static_cast<uint8_t>(value | 0x80));
		bytes.push_back(static_cast<uint8_t>(value));
	};
	const auto put_signed = [&](int64_t value) { put(static_cast<uint64_t>(value) << 1 ^ static_cast<uint64_t>(value >> 63)); };
	const auto same = [](const Mark &x, const Mark &y) {
		return x.guest == y.guest && x.state == y.state && (x.state != Origin::State::fast_x87 || x.restart.id == y.restart.id);
	};
	bytes.reserve(4 * marks.size());
	uint32_t guest = 0;
	for (size_t i = 0; i < marks.size();) {
		size_t end = i + 1;
		while (end < marks.size() && same(marks[i], marks[end]))
			++end;
		const size_t words = (end < marks.size() ? marks[end].word : a.size()) - marks[i].word;
		if (words) {
			put(words << 3 | static_cast<uint64_t>(marks[i].write) << 2 | static_cast<uint64_t>(marks[i].state));
			put_signed(static_cast<int64_t>(marks[i].guest) - guest);
			guest = marks[i].guest;
			if (marks[i].state == Origin::State::fast_x87)
				put_signed(static_cast<int64_t>(a.at(marks[i].restart)) - static_cast<int64_t>(marks[i].word));
		}
		i = end;
	}
}

bool BlockTranslator::ordered(const Operand &memory) const
{
	if (options.ordering == MemoryOrdering::hardware)
		return false;
	const bool stack = memory.base == rsp && memory.index == no_register && !memory.rip_relative && memory.segment == Segment::none;
	return options.order_stack || !stack;
}

Address BlockTranslator::address(const Operand &memory, bool plain_base)
{
	const bool truncate = current->address_size == 4;
	const bool segmented = memory.segment == Segment::gs || memory.segment == Segment::fs;
	const int64_t segment_base = memory.segment == Segment::gs ? state_offset::gs_base : state_offset::fs_base;
	uint8_t base = a64::zr;
	int64_t offset = memory.value;
	constant_address = false;
	if (memory.rip_relative) {
		const uint64_t value = next_address + static_cast<uint64_t>(memory.value);
		if (!constant_valid || constant_value != value) {
			a.mov_imm(constant_register, value);
			constant_valid = true;
			constant_value = value;
		}
		constant_address = !truncate && memory.index == no_register && memory.segment == Segment::none;
		constant_address_value = value;
		base = constant_register;
		offset = 0;
	} else if (memory.base != no_register)
		base = host_register[memory.base];
	if (region)
		for (const uint8_t reg : {memory.base, memory.index})
			if (reg != no_register && core_may_change(reg))
				a.ldr(host_register[reg], state_register, static_cast<int64_t>(state_offset::gpr + 8 * reg), 8);
	if (memory.index != no_register) {
		const uint8_t shift_amount = static_cast<uint8_t>(__builtin_ctz(memory.scale));
		a.add(address_register, base, host_register[memory.index], Shift::lsl, shift_amount);
		base = address_register;
	}
	if (segmented && !truncate) {
		a.ldr(s5, state_register, segment_base, 8);
		a.add(address_register, base == a64::zr ? s5 : base, base == a64::zr ? a64::zr : s5);
		base = address_register;
	}
	if (base == a64::zr || truncate || (plain_base && offset != 0)) {
		// Everything into x16: an absolute address, a 32-bit address or an access that takes a base register alone.
		if (base == a64::zr) {
			a.mov_imm(address_register, static_cast<uint64_t>(offset));
		} else if (offset > 0 && offset < 4096) {
			a.add_imm(address_register, base, static_cast<uint32_t>(offset));
		} else if (offset < 0 && offset > -4096) {
			a.sub_imm(address_register, base, static_cast<uint32_t>(-offset));
		} else if (offset != 0) {
			a.mov_imm(s5, static_cast<uint64_t>(offset));
			a.add(address_register, base, s5);
		} else if (base != address_register)
			a.mov(address_register, base);
		if (truncate) {
			a.mov(address_register, address_register, false);
			// The segment base comes after the cut.
			if (segmented) {
				a.ldr(s5, state_register, segment_base, 8);
				a.add(address_register, address_register, s5);
			}
		}
		return {address_register, 0};
	}
	return {base, offset};
}

void BlockTranslator::effective_address(uint8_t target, const Operand &memory, bool is64)
{
	// lea: the address without its segment base.
	Operand plain = memory;
	plain.segment = Segment::none;
	const Address computed = address(plain, true);
	a.mov(target, computed.base, is64);
}

void BlockTranslator::check_alignment(const Operand &memory, const Address &at)
{
	const unsigned multiple = std::exchange(alignment, 0);
	if (!multiple)
		return;
	if (constant_address && at.base == constant_register) {
		if ((constant_address_value + static_cast<uint64_t>(at.offset)) % multiple)
			a.b(runtime_exit(ExitReason::fault));
		return;
	}
	if (memory.base != no_register && at.base == host_register[memory.base]) {
		Aligned &known = aligned[memory.base];
		const uint32_t offset = static_cast<uint32_t>(at.offset);
		if (known.multiple >= multiple && (offset - known.offset) % multiple == 0)
			return;
		known = {multiple, offset % multiple};
	}
	uint8_t base = at.base;
	if (const uint32_t offset = static_cast<uint32_t>(at.offset) % multiple) {
		a.add_imm(s5, base, offset);
		base = s5;
	}
	a.and_imm(s5, base, multiple - 1);
	a.cbnz(s5, runtime_exit(ExitReason::fault));
}

void BlockTranslator::forget_written(const Instruction &instruction)
{
	const Operand &target = instruction.operands[0];
	const Mnemonic mnemonic = instruction.mnemonic;
	switch (mnemonic) {
	// These write no register but their first operand.
	case Mnemonic::mov: case Mnemonic::movzx: case Mnemonic::movsx: case Mnemonic::movsxd: case Mnemonic::lea: case Mnemonic::add:
	case Mnemonic::sub: case Mnemonic::and_: case Mnemonic::or_: case Mnemonic::xor_: case Mnemonic::cmp: case Mnemonic::test:
		if (target.kind == OperandKind::reg)
			aligned[target.reg >= high_byte_base ? target.reg - high_byte_base : target.reg] = {};
		return;
	default: break;
	}
	// Nor do vector instructions, but for the string compares, which leave an index in RCX.
	if (((mnemonic >= sse_first && mnemonic <= sse_last) || (mnemonic >= avx_first && mnemonic <= avx_last)) &&
		!string_compare_supported(instruction)) {
		if (target.kind == OperandKind::reg)
			aligned[target.reg] = {};
		return;
	}
	aligned = {};
}

void BlockTranslator::load_memory(uint8_t target, const Operand &memory, unsigned size)
{
	const bool order = ordered(memory);
	if (order && options.ordering == MemoryOrdering::rcpc) {
		const Address at = address(memory, true);
		ordered_access(target, at.base, size, false);
		return;
	}
	Address at = address(memory, false);
	if (!fits_offset(at.offset, size)) {
		a.mov_imm(s5, static_cast<uint64_t>(at.offset));
		a.add(address_register, at.base, s5);
		at = {address_register, 0};
	}
	a.ldr(target, at.base, at.offset, size);
	if (order) {
		a.dmb(a64::Barrier::ishld);
		++stats.barriers;
	} else
		++stats.plain_accesses;
}

void BlockTranslator::store_memory(uint8_t source, const Operand &memory, unsigned size)
{
	const bool order = ordered(memory);
	if (order && options.ordering == MemoryOrdering::rcpc) {
		const Address at = address(memory, true);
		ordered_access(source, at.base, size, true);
		return;
	}
	Address at = address(memory, false);
	if (!fits_offset(at.offset, size)) {
		a.mov_imm(s5, static_cast<uint64_t>(at.offset));
		a.add(address_register, at.base, s5);
		at = {address_register, 0};
	}
	if (order) {
		a.dmb(a64::Barrier::ishst);
		++stats.barriers;
	} else
		++stats.plain_accesses;
	a.str(source, at.base, at.offset, size);
}

void BlockTranslator::ordered_access(uint8_t reg, uint8_t base, unsigned size, bool store)
{
	const bool check = size > 1 && !(constant_address && base == constant_register && constant_address_value % size == 0);
	if (check) {
		// An address that is not a multiple of the size takes the out-of-line path: a plain access and a barrier. The test leaves
		// NZCV alone.
		Unaligned path{a.label(), a.label(), reg, base, size, store, here()};
		a.and_imm(s5, base, size - 1);
		a.cbnz(s5, path.start);
		unaligned.push_back(path);
		++stats.alignment_checks;
	}
	if (store) {
		a.stlr(reg, base, size);
		++stats.ordered_stores;
	} else {
		a.ldapr(reg, base, size);
		++stats.ordered_loads;
	}
	if (check)
		a.bind(unaligned.back().back);
}

uint8_t BlockTranslator::read(const Operand &operand, uint8_t target, bool may_alias)
{
	switch (operand.kind) {
	case OperandKind::reg: {
		if (operand.reg >= high_byte_base) {
			a.ubfx(target, host_register[operand.reg - high_byte_base], 8, 8);
			return target;
		}
		const uint8_t reg = host_register[operand.reg];
		// A 4-byte value is used only by W-form instructions, which ignore the upper half: no copy is needed for those either.
		if (operand.size >= 4 && may_alias)
			return reg;
		if (operand.size == 8)
			a.mov(target, reg);
		else if (operand.size == 4)
			a.mov(target, reg, false);
		else
			a.ubfx(target, reg, 0, static_cast<uint8_t>(operand.size * 8), false);
		return target;
	}
	case OperandKind::mem: load_memory(target, operand, operand.size); return target;
	case OperandKind::imm: {
		uint64_t value = static_cast<uint64_t>(operand.value);
		if (operand.size < 8)
			value &= (1ull << (operand.size * 8)) - 1;
		a.mov_imm(target, value, operand.size == 8);
		return target;
	}
	default: throw std::logic_error("operand has no value");
	}
}

void BlockTranslator::write(const Operand &operand, uint8_t source)
{
	if (operand.kind == OperandKind::mem) {
		store_memory(source, operand, operand.size);
		return;
	}
	if (operand.reg >= high_byte_base) {
		a.bfi(host_register[operand.reg - high_byte_base], source, 8, 8);
		return;
	}
	const uint8_t reg = host_register[operand.reg];
	switch (operand.size) {
	case 8: if (reg != source) a.mov(reg, source); break;
	// A 32-bit write clears the upper half, as a W-register write does.
	case 4: a.mov(reg, source, false); break;
	default: a.bfi(reg, source, 0, static_cast<uint8_t>(operand.size * 8)); break;
	}
}

void BlockTranslator::read_signed(const Operand &operand, uint8_t target, unsigned to_size)
{
	const uint8_t value = read(operand, target, false);
	const bool is64 = to_size == 8;
	a.sbfx(target, value, 0, static_cast<uint8_t>(operand.size * 8), is64);
}

void BlockTranslator::normalize_carry()
{
	if (!carry_inverted) {
		a.cfinv();
		carry_inverted = true;
	}
}

Cond BlockTranslator::condition(uint8_t x86)
{
	const bool negate = x86 & 1;
	Cond cond;
	switch (x86 >> 1) {
	case 0: cond = Cond::vs; break;
	case 1: cond = carry_inverted ? Cond::cc : Cond::cs; break;
	case 2: cond = Cond::eq; break;
	case 3:
		// CF or ZF: only LS tests that, and only with C inverted.
		normalize_carry();
		cond = Cond::ls;
		break;
	case 4: cond = Cond::mi; break;
	case 6: cond = Cond::lt; break;
	case 7: cond = Cond::le; break;
	default: throw std::logic_error("parity has no host condition");
	}
	return negate ? a64::invert(cond) : cond;
}

void BlockTranslator::arithmetic(const Instruction &instruction)
{
	const Operand &target = instruction.operands[0];
	const Operand &source = instruction.operands[1];
	const Mnemonic mnemonic = instruction.mnemonic;
	const unsigned size = target.size;
	const bool is64 = size == 8;
	const bool flags = flags_wanted(all_flags);
	const bool writes = mnemonic != Mnemonic::cmp && mnemonic != Mnemonic::test;
	const bool logical = mnemonic == Mnemonic::and_ || mnemonic == Mnemonic::or_ || mnemonic == Mnemonic::xor_ ||
		mnemonic == Mnemonic::test;
	const uint8_t left = locked_old != a64::zr ? locked_old : read(target, s0);
	const bool store = locked_old == a64::zr;
	// adc and sbb of memory store before they set the flags: when the store faults and runs again, CF is an input.
	const bool store_first = store && target.kind == OperandKind::mem && (mnemonic == Mnemonic::adc || mnemonic == Mnemonic::sbb);
	// The result goes straight to a full-width destination register.
	const bool direct = writes && target.kind == OperandKind::reg && size >= 4 && target.reg < high_byte_base;
	const uint8_t result = direct ? host_register[target.reg] : s2;
	if (size >= 4 && source.kind == OperandKind::imm && source.value > -4096 && source.value < 4096 &&
		(mnemonic == Mnemonic::add || mnemonic == Mnemonic::sub || mnemonic == Mnemonic::cmp)) {
		// add, sub or cmp with a small immediate: one instruction, the opposite one for a negative immediate. Adding -n and
		// subtracting n give the same result, N, Z and V, and C keeps the sense of the x86 instruction either way: CF for add,
		// its inverse for sub and cmp (adding 2^w - n carries exactly when a >= n).
		// With no flag to set, cmp has nothing left to do: as a destination of the form without flags, 31 is sp, not zr.
		if (!writes && !flags)
			return;
		const bool subtract = (mnemonic != Mnemonic::add) != (source.value < 0);
		const uint32_t amount = static_cast<uint32_t>(source.value < 0 ? -source.value : source.value);
		if (flags && flags_wanted(AF)) {
			const uint64_t operand = static_cast<uint64_t>(source.value);
			if (!a.eor_imm(adjust_register, left, operand)) {
				a.mov_imm(s1, operand);
				a.eor(adjust_register, left, s1);
			}
		}
		const uint8_t destination = writes ? result : a64::zr;
		if (subtract)
			a.sub_imm(destination, left, amount, false, is64, flags);
		else
			a.add_imm(destination, left, amount, false, is64, flags);
		if (flags) {
			carry_inverted = mnemonic != Mnemonic::add;
			if (flags_wanted(PF)) {
				if (!writes)
					subtract ? a.sub_imm(parity_register, left, amount, false, is64) : a.add_imm(parity_register, left, amount, false, is64);
				else
					a.mov(parity_register, result);
			}
		}
		if (writes && !direct && store)
			write(target, result);
		return;
	}
	const uint8_t right = read(source, s1);
	if (size >= 4) {
		if (flags && !logical && flags_wanted(AF))
			a.eor(adjust_register, left, right);
		switch (mnemonic) {
		case Mnemonic::add: a.add(result, left, right, Shift::lsl, 0, is64, flags); carry_inverted = false; break;
		case Mnemonic::sub: case Mnemonic::cmp:
			a.sub(writes ? result : a64::zr, left, right, Shift::lsl, 0, is64, flags);
			carry_inverted = true;
			break;
		case Mnemonic::adc:
			if (carry_inverted) {
				a.cfinv();
				carry_inverted = false;
			}
			a.adc(result, left, right, is64, flags && !store_first);
			if (store_first) {
				write(target, result);
				if (flags)
					a.adc(a64::zr, left, right, is64, true);
			}
			break;
		case Mnemonic::sbb:
			normalize_carry();
			a.sbc(result, left, right, is64, flags && !store_first);
			if (store_first) {
				write(target, result);
				if (flags)
					a.sbc(a64::zr, left, right, is64, true);
			}
			break;
		case Mnemonic::and_: case Mnemonic::test:
			a.and_(writes ? result : a64::zr, left, right, is64, flags);
			carry_inverted = false;
			break;
		case Mnemonic::or_: case Mnemonic::xor_:
			if (mnemonic == Mnemonic::or_)
				a.orr(result, left, right, Shift::lsl, 0, is64);
			else
				a.eor(result, left, right, Shift::lsl, 0, is64);
			if (flags) {
				a.and_(a64::zr, result, result, is64, true);
				carry_inverted = false;
			}
			break;
		default: throw std::logic_error("not an arithmetic instruction");
		}
		// The parity source must be the result; for cmp and test it was not kept, so compute it.
		if (flags && flags_wanted(PF)) {
			if (!writes) {
				if (mnemonic == Mnemonic::cmp)
					a.sub(parity_register, left, right, Shift::lsl, 0, is64);
				else
					a.and_(parity_register, left, right, is64);
			} else
				a.mov(parity_register, result);
		}
		if (writes && !direct && store && !store_first)
			write(target, result);
		return;
	}
	// 8 and 16 bits: operate on values moved to the top of a W register, so N, Z, C and V come out for the narrow width.
	const uint8_t top = static_cast<uint8_t>(32 - size * 8);
	if (flags && flags_wanted(AF))
		a.eor(adjust_register, left, right);
	switch (mnemonic) {
	case Mnemonic::adc: case Mnemonic::sbb: {
		// In 32 bits with the carry added or taken: CF is bit `bits` of the sum or difference, OF from the operands' signs.
		const uint8_t bits = static_cast<uint8_t>(size * 8);
		a.cset(s4, condition(2));
		if (mnemonic == Mnemonic::adc) {
			a.add(s2, left, right, Shift::lsl, 0, false);
			a.add(s2, s2, s4, Shift::lsl, 0, false);
		} else {
			a.sub(s2, left, right, Shift::lsl, 0, false);
			a.sub(s2, s2, s4, Shift::lsl, 0, false);
		}
		if (store_first)
			write(target, s2);
		if (flags) {
			if (mnemonic == Mnemonic::adc) {
				a.eor(s3, left, s2, Shift::lsl, 0, false);
				a.eor(s4, right, s2, Shift::lsl, 0, false);
			} else {
				a.eor(s3, left, right, Shift::lsl, 0, false);
				a.eor(s4, left, s2, Shift::lsl, 0, false);
			}
			a.and_(s3, s3, s4, false);
			a.ubfx(s3, s3, static_cast<uint8_t>(bits - 1), 1, false);
			a.ubfx(s4, s2, bits, 1, false);
			a.orr(s3, s3, s4, Shift::lsl, 1, false);
			a.lsl_imm(s4, s2, top, false);
			a.and_(a64::zr, s4, s4, false, true);
			a.rmif(s3, 0, 0b0011);
			carry_inverted = false;
		}
		break;
	}
	case Mnemonic::add: case Mnemonic::sub: case Mnemonic::cmp:
		if (flags) {
			a.lsl_imm(s3, left, top, false);
			a.lsl_imm(s4, right, top, false);
			if (mnemonic == Mnemonic::add) {
				a.add(s2, s3, s4, Shift::lsl, 0, false, true);
				carry_inverted = false;
			} else {
				a.sub(s2, s3, s4, Shift::lsl, 0, false, true);
				carry_inverted = true;
			}
			a.lsr_imm(s2, s2, top, false);
		} else if (mnemonic == Mnemonic::add)
			a.add(s2, left, right, Shift::lsl, 0, false);
		else
			a.sub(s2, left, right, Shift::lsl, 0, false);
		break;
	default:
		if (mnemonic == Mnemonic::and_ || mnemonic == Mnemonic::test)
			a.and_(s2, left, right, false);
		else if (mnemonic == Mnemonic::or_)
			a.orr(s2, left, right, Shift::lsl, 0, false);
		else
			a.eor(s2, left, right, Shift::lsl, 0, false);
		if (flags) {
			a.lsl_imm(s3, s2, top, false);
			a.and_(a64::zr, s3, s3, false, true);
			carry_inverted = false;
		}
		break;
	}
	if (flags && flags_wanted(PF))
		a.mov(parity_register, s2);
	if (writes && store && !store_first)
		write(target, s2);
}

void BlockTranslator::unary(const Instruction &instruction)
{
	const Operand &target = instruction.operands[0];
	const unsigned size = target.size;
	const bool is64 = size == 8;
	const Mnemonic mnemonic = instruction.mnemonic;
	const uint8_t value = locked_old != a64::zr ? locked_old : read(target, s0);
	const bool store = locked_old == a64::zr;
	if (mnemonic == Mnemonic::not_) {
		a.orn(s2, a64::zr, value, is64 || size < 4 ? true : false);
		write(target, s2);
		return;
	}
	const bool flags = flags_wanted(all_flags & ~(mnemonic == Mnemonic::neg ? 0 : CF));
	const bool keep_carry = mnemonic != Mnemonic::neg && flags_wanted(CF);
	if (keep_carry)
		a.mrs_nzcv(s3);
	if (flags && flags_wanted(AF)) {
		// inc and dec: the other operand is 1; neg: 0 - value.
		if (mnemonic == Mnemonic::neg)
			a.mov(adjust_register, value);
		else
			a.eor_imm(adjust_register, value, 1);
	}
	const uint8_t top = size >= 4 ? 0 : static_cast<uint8_t>(32 - size * 8);
	uint8_t operand = value;
	if (top) {
		a.lsl_imm(s4, value, top, false);
		operand = s4;
	}
	const bool w = !(size == 8);
	if (top) {
		a.mov_imm(s1, uint64_t(1) << top, false);
	}
	switch (mnemonic) {
	case Mnemonic::inc:
		if (top)
			a.add(s2, operand, s1, Shift::lsl, 0, false, flags);
		else
			a.add_imm(s2, operand, 1, false, !w, flags);
		break;
	case Mnemonic::dec:
		if (top)
			a.sub(s2, operand, s1, Shift::lsl, 0, false, flags);
		else
			a.sub_imm(s2, operand, 1, false, !w, flags);
		break;
	default: a.sub(s2, a64::zr, operand, Shift::lsl, 0, !w, flags); break;
	}
	if (top)
		a.lsr_imm(s2, s2, top, false);
	if (keep_carry)
		a.rmif(s3, 28, 0b0010);
	else if (flags)
		carry_inverted = mnemonic != Mnemonic::inc;
	if (flags && flags_wanted(PF))
		a.mov(parity_register, s2);
	if (store)
		write(target, s2);
}

void BlockTranslator::branch_if_split(uint8_t base, unsigned size, Assembler::Label split)
{
	// The first and last byte differ in bit 4 exactly when the access crosses 16 bytes (size is at most 8).
	a.add_imm(s5, base, size - 1);
	a.eor(s5, s5, base);
	a.tbnz(s5, 4, split);
}

void BlockTranslator::split_exit(Assembler::Label split)
{
	a.bind(split);
	if (!carry_inverted)
		a.cfinv();
	exit_with(ExitReason::cpuid, next_address - current->length);
}

void BlockTranslator::locked(const Instruction &instruction)
{
	// lock add, sub, and, or, xor, inc, dec, not and neg on memory: one LSE atomic with acquire and release (as xadd), which leaves
	// the old value in s0; then the flags come from it and the operand as for the instruction without lock, arithmetic() and unary()
	// computing the result without storing it. neg has no atomic: a CAS loop. NZCV is untouched until then, so inc and dec keep CF.
	const Operand &target = instruction.operands[0];
	const unsigned size = target.size;
	const Mnemonic mnemonic = instruction.mnemonic;
	const Address at = address(target, true);
	if (at.base != address_register)
		a.mov(address_register, at.base);
	uint8_t operand = s3;
	switch (mnemonic) {
	case Mnemonic::inc: a.mov_imm(s3, 1); break;
	case Mnemonic::dec: a.mov_imm(s3, ~uint64_t(0)); break;
	case Mnemonic::not_: a.mov_imm(s3, ~uint64_t(0)); break;
	case Mnemonic::neg: break;
	case Mnemonic::adc: case Mnemonic::sbb: {
		// A CAS loop on old plus or minus the source and CF (s4), NZCV kept in s6 across it for arithmetic() to read. The loop leaves
		// NZCV alone, for a casal that faults the second time round.
		operand = read(instruction.operands[1], s1);
		a.cset(s4, condition(2), true);
		a.mrs_nzcv(s6);
		const Assembler::Label retry = a.label(), done = a.label(), split = a.label();
		auto result = [&]() {
			if (mnemonic == Mnemonic::adc) {
				a.add(s3, s0, operand);
				a.add(s3, s3, s4);
			} else {
				a.sub(s3, s0, operand);
				a.sub(s3, s3, s4);
			}
		};
		if (size > 1)
			branch_if_split(address_register, size, split);
		a.ldr(s0, address_register, 0, size);
		a.bind(retry);
		result();
		a.mov(s2, s0);
		a.casal(s2, s3, address_register, size);
		a.eor(s3, s2, s0);
		a.cbz(s3, done);
		a.mov(s0, s2);
		a.b(retry);
		if (size > 1)
			split_exit(split);
		a.bind(done);
		a.msr_nzcv(s6);
		locked_old = s0;
		arithmetic(instruction);
		locked_old = a64::zr;
		return;
	}
	default: {
		Operand source = instruction.operands[1];
		operand = read(source, s1);
		if (mnemonic == Mnemonic::sub) {
			a.sub(s3, a64::zr, operand);
			operand = s3;
		} else if (mnemonic == Mnemonic::and_) {
			a.orn(s3, a64::zr, operand);
			operand = s3;
		}
		break;
	}
	}
	const Assembler::Label split = a.label(), join = a.label();
	if (size > 1)
		branch_if_split(address_register, size, split);
	switch (mnemonic) {
	case Mnemonic::add: case Mnemonic::sub: case Mnemonic::inc: case Mnemonic::dec: a.ldaddal(operand, s0, address_register, size); break;
	case Mnemonic::and_: a.ldclral(operand, s0, address_register, size); break;
	case Mnemonic::or_: a.ldsetal(operand, s0, address_register, size); break;
	case Mnemonic::xor_: case Mnemonic::not_: a.ldeoral(operand, s0, address_register, size); break;
	default: {
		// neg: s0 the value seen, s3 its negation, s2 what the compare and swap found.
		const Assembler::Label retry = a.label(), done = a.label();
		a.ldr(s0, address_register, 0, size);
		a.bind(retry);
		a.sub(s3, a64::zr, s0);
		a.mov(s2, s0);
		a.casal(s2, s3, address_register, size);
		a.sub(a64::zr, s2, s0, Shift::lsl, 0, true, true);
		a.b(Cond::eq, done);
		a.mov(s0, s2);
		a.b(retry);
		a.bind(done);
		break;
	}
	}
	if (size > 1) {
		a.b(join);
		split_exit(split);
		a.bind(join);
	}
	if (mnemonic == Mnemonic::not_)
		return;
	locked_old = s0;
	if (mnemonic == Mnemonic::inc || mnemonic == Mnemonic::dec || mnemonic == Mnemonic::neg)
		unary(instruction);
	else
		arithmetic(instruction);
	locked_old = a64::zr;
}

void BlockTranslator::shift(const Instruction &instruction)
{
	const Operand &target = instruction.operands[0];
	const Operand &count_operand = instruction.operands[1];
	const unsigned size = target.size;
	const bool is64 = size == 8;
	const unsigned bits = size * 8;
	const Mnemonic mnemonic = instruction.mnemonic;
	if (count_operand.kind == OperandKind::imm) {
		const unsigned count = shift_count(instruction);
		if (count == 0) {
			// Nothing shifts and no flag changes, but a 32-bit register is still written, so its upper half clears.
			if (target.kind == OperandKind::reg && size == 4)
				a.mov(host_register[target.reg], host_register[target.reg], false);
			return;
		}
		if (count >= bits)
			throw std::logic_error("narrow shift beyond its width");
		uint8_t value = read(target, s0);
		if (mnemonic == Mnemonic::sar && size < 4) {
			a.sbfx(s0, value, 0, static_cast<uint8_t>(bits), false);
			value = s0;
		}
		const bool w = !is64;
		// Without flags to compute from the operand afterwards, a full-width register takes the result directly.
		const bool direct = !flags_wanted(all_flags) && target.kind == OperandKind::reg && size >= 4 && target.reg < high_byte_base;
		const uint8_t result = direct ? host_register[target.reg] : s2;
		switch (mnemonic) {
		case Mnemonic::shl: a.lsl_imm(result, value, static_cast<uint8_t>(count), !w); break;
		case Mnemonic::shr: a.lsr_imm(result, value, static_cast<uint8_t>(count), !w); break;
		default: a.asr_imm(result, value, static_cast<uint8_t>(count), !w); break;
		}
		if (direct)
			return;
		if (flags_wanted(all_flags)) {
			// N and Z from the result at the top of the register; C is the last bit shifted out, V is defined for a count of one.
			const uint8_t top = static_cast<uint8_t>((is64 ? 64 : 32) - bits);
			const unsigned out = mnemonic == Mnemonic::shl ? bits - count : count - 1;
			a.ubfx(s3, value, static_cast<uint8_t>(out), 1, true);
			if (count == 1 && mnemonic != Mnemonic::sar) {
				// shl: OF = top bit of the result xor CF; shr: OF = top bit of the operand.
				a.ubfx(s4, mnemonic == Mnemonic::shl ? s2 : value, static_cast<uint8_t>(bits - 1), 1, true);
				if (mnemonic == Mnemonic::shl)
					a.eor(s4, s4, s3);
				a.orr(s3, s4, s3, Shift::lsl, 1);
			} else
				a.lsl_imm(s3, s3, 1);
			if (top) {
				a.lsl_imm(s4, s2, top, false);
				a.and_(a64::zr, s4, s4, false, true);
			} else
				a.and_(a64::zr, s2, s2, is64, true);
			a.rmif(s3, 0, 0b0011);
			carry_inverted = false;
			if (flags_wanted(PF))
				a.mov(parity_register, s2);
		}
		write(target, s2);
		return;
	}
	if (size < 4) {
		narrow_shift_by_cl(instruction);
		return;
	}
	// By CL: a count of zero changes nothing at all, not even the flags. Both ways leave C inverted.
	if (flags_wanted(all_flags))
		normalize_carry();
	const Assembler::Label skip = a.label();
	if (target.kind == OperandKind::reg && size == 4)
		a.mov(host_register[target.reg], host_register[target.reg], false);
	a.and_imm(s1, host_register[rcx], is64 ? 63 : 31, false);
	a.cbz(s1, skip, false);
	const uint8_t value = read(target, s0);
	switch (mnemonic) {
	case Mnemonic::shl: a.lslv(s2, value, s1, is64); break;
	case Mnemonic::shr: a.lsrv(s2, value, s1, is64); break;
	default: a.asrv(s2, value, s1, is64); break;
	}
	if (flags_wanted(all_flags)) {
		// C: the last bit out. V: undefined beyond a count of one, and computed as for one.
		if (mnemonic == Mnemonic::shl) {
			a.mov_imm(s3, bits, false);
			a.sub(s3, s3, s1, Shift::lsl, 0, false);
			a.lsrv(s3, value, s3, true);
		} else {
			a.sub_imm(s3, s1, 1, false, false);
			a.lsrv(s3, value, s3, true);
		}
		a.and_imm(s3, s3, 1);
		// V as for a count of one, the only count that defines it: shl, top bit of the result xor CF; shr, top bit of the operand.
		if (mnemonic != Mnemonic::sar) {
			a.ubfx(s4, mnemonic == Mnemonic::shl ? s2 : value, static_cast<uint8_t>(bits - 1), 1, true);
			if (mnemonic == Mnemonic::shl)
				a.eor(s4, s4, s3);
			a.orr(s3, s4, s3, Shift::lsl, 1);
		} else
			a.lsl_imm(s3, s3, 1);
		a.and_(a64::zr, s2, s2, is64, true);
		a.rmif(s3, 0, 0b0011);
		carry_inverted = false;
		if (flags_wanted(PF))
			a.mov(parity_register, s2);
	}
	write(target, s2);
	if (flags_wanted(all_flags))
		a.cfinv();
	a.bind(skip);
	if (flags_wanted(all_flags))
		carry_inverted = true;
}

void BlockTranslator::narrow_shift_by_cl(const Instruction &instruction)
{
	// 8 and 16 bits by CL: the count is CL modulo 32, so it may pass the width. The zero-extended (sar: sign-extended) value shifts in
	// a 64-bit register; CF is the last bit out (for shl, bit `bits` of the shifted value), OF as for a count of one, the result's low
	// bits give SF, ZF and PF. A count of zero changes nothing; both ways leave C inverted.
	const Operand &target = instruction.operands[0];
	const Mnemonic mnemonic = instruction.mnemonic;
	const unsigned bits = target.size * 8;
	const bool flags = flags_wanted(all_flags);
	if (flags)
		normalize_carry();
	const Assembler::Label skip = a.label();
	a.and_imm(s1, host_register[rcx], 31, false);
	a.cbz(s1, skip, false);
	read(target, s0, false);
	if (mnemonic == Mnemonic::sar)
		a.sbfx(s0, s0, 0, static_cast<uint8_t>(bits));
	switch (mnemonic) {
	case Mnemonic::shl: a.lslv(s2, s0, s1); break;
	case Mnemonic::shr: a.lsrv(s2, s0, s1); break;
	default: a.asrv(s2, s0, s1); break;
	}
	if (flags) {
		if (mnemonic == Mnemonic::shl) {
			a.ubfx(s3, s2, static_cast<uint8_t>(bits), 1);
			a.ubfx(s4, s2, static_cast<uint8_t>(bits - 1), 1);
			a.eor(s4, s4, s3);
		} else {
			a.sub_imm(s3, s1, 1, false, false);
			a.lsrv(s3, s0, s3);
			a.and_imm(s3, s3, 1);
			if (mnemonic == Mnemonic::shr)
				a.ubfx(s4, s0, static_cast<uint8_t>(bits - 1), 1);
			else
				a.mov_imm(s4, 0);
		}
		a.orr(s4, s4, s3, Shift::lsl, 1);
		a.lsl_imm(s3, s2, static_cast<uint8_t>(32 - bits), false);
		a.and_(a64::zr, s3, s3, false, true);
		a.rmif(s4, 0, 0b0011);
		if (flags_wanted(PF))
			a.mov(parity_register, s2);
	}
	write(target, s2);
	if (flags)
		a.cfinv();
	a.bind(skip);
	if (flags)
		carry_inverted = true;
}

void BlockTranslator::rotate(const Instruction &instruction)
{
	// rol and ror: CF and OF only (OF as for a count of one), SF, ZF, AF and PF stay. The count is masked to 5 bits (6 at 64); a
	// masked count of 0 changes nothing, else CF is set even when the count modulo the width is 0. 8- and 16-bit values are
	// replicated across 32 bits, so a 32-bit rotate by the masked count rotates them modulo their width; rol is ror by the negated
	// count.
	const Operand &target = instruction.operands[0];
	const Operand &count_operand = instruction.operands[1];
	const bool is_rol = instruction.mnemonic == Mnemonic::rol;
	const unsigned size = target.size, bits = size * 8;
	const bool is64 = size == 8;
	const bool flags = flags_wanted(CF | OF);
	const bool by_cl = count_operand.kind != OperandKind::imm;
	const Assembler::Label skip = a.label();
	if (by_cl) {
		if (flags)
			normalize_carry();
		if (target.kind == OperandKind::reg && size == 4)
			a.mov(host_register[target.reg], host_register[target.reg], false);
		a.and_imm(s1, host_register[rcx], is64 ? 63 : 31, false);
		a.cbz(s1, skip, false);
	} else if (shift_count(instruction) == 0) {
		if (target.kind == OperandKind::reg && size == 4)
			a.mov(host_register[target.reg], host_register[target.reg], false);
		return;
	}
	uint8_t value = read(target, s0, false);
	if (size == 1) {
		a.orr(s0, value, value, Shift::lsl, 8, false);
		value = s0;
	}
	if (size <= 2) {
		a.orr(s0, value, value, Shift::lsl, 16, false);
		value = s0;
	}
	const uint32_t sf = is64 ? 0x80000000u : 0;
	if (by_cl) {
		uint8_t amount = s1;
		if (is_rol) {
			a.sub(s3, a64::zr, s1, Shift::lsl, 0, false);
			amount = s3;
		}
		a.emit(sf | 0x1ac02c00u | uint32_t(amount) << 16 | uint32_t(value) << 5 | s2); // rorv
	} else {
		const unsigned width = is64 ? 64 : 32;
		const unsigned count = shift_count(instruction) % width;
		const unsigned amount = is_rol ? (width - count) % width : count;
		a.emit((is64 ? 0x93c00000u : 0x13800000u) | uint32_t(value) << 16 | amount << 10 | uint32_t(value) << 5 | s2); // extr
	}
	if (flags) {
		// s3 CF, s4 OF: rol, the low bit and the top bit xor CF; ror, the top bit and the top bit xor the one below.
		a.ubfx(s3, s2, is_rol ? 0 : static_cast<uint8_t>(bits - 1), 1);
		a.ubfx(s4, s2, static_cast<uint8_t>(bits - 1), 1);
		if (is_rol)
			a.eor(s4, s4, s3);
		else {
			a.ubfx(s1, s2, static_cast<uint8_t>(bits - 2), 1);
			a.eor(s4, s4, s1);
		}
		a.orr(s4, s4, s3, Shift::lsl, 1);
		a.rmif(s4, 0, 0b0011);
		carry_inverted = false;
	}
	write(target, s2);
	if (by_cl) {
		if (flags)
			a.cfinv();
		a.bind(skip);
		if (flags)
			carry_inverted = true;
	}
}

void BlockTranslator::rotate_carry(const Instruction &instruction)
{
	// rcl and rcr rotate the value and CF, bits + 1 of them, by the masked count modulo 9 and 17 at 8 and 16 bits. With n that
	// count (1 to bits) and B the width, on the zero-extended value v and c the carry:
	//   rcl: (v << n) | (c << (n - 1)) | ((v >> 1) >> (B - n)), CF bit B - n of v, OF the top bit of the result xor CF;
	//   rcr: (v >> n) | (c << (B - n)) | ((v << 1) << (B - n)), CF bit n - 1 of v, OF the top bit of v xor c.
	// n of 0 changes nothing (OF is undefined then). SF, ZF, AF and PF stay.
	const Operand &target = instruction.operands[0];
	const Operand &count_operand = instruction.operands[1];
	const bool is_rcl = instruction.mnemonic == Mnemonic::rcl;
	const unsigned size = target.size, bits = size * 8;
	const bool is64 = size == 8;
	const bool by_cl = count_operand.kind != OperandKind::imm;
	const Assembler::Label skip = a.label();
	if (by_cl) {
		normalize_carry();
		if (target.kind == OperandKind::reg && size == 4)
			a.mov(host_register[target.reg], host_register[target.reg], false);
		a.and_imm(s1, host_register[rcx], is64 ? 63 : 31, false);
		a.cbz(s1, skip, false);
		if (bits < 32) {
			a.mov_imm(s3, bits + 1);
			a.udiv(s2, s1, s3);
			a.msub(s1, s2, s3, s1);
			a.cbz(s1, skip);
		}
	} else {
		const unsigned masked = shift_count(instruction);
		if (masked == 0) {
			if (target.kind == OperandKind::reg && size == 4)
				a.mov(host_register[target.reg], host_register[target.reg], false);
			return;
		}
		if (bits < 32 && masked % (bits + 1) == 0)
			return;
		a.mov_imm(s1, bits < 32 ? masked % (bits + 1) : masked);
	}
	a.cset(s6, condition(2), true);
	read(target, s0, false);
	// s5: B - n.
	a.mov_imm(s5, bits);
	a.sub(s5, s5, s1);
	if (is_rcl) {
		a.lslv(s2, s0, s1);
		a.sub_imm(s3, s1, 1);
		a.lslv(s3, s6, s3);
		a.orr(s2, s2, s3);
		a.lsr_imm(s3, s0, 1);
		a.lsrv(s3, s3, s5);
		a.orr(s2, s2, s3);
		a.lsrv(s3, s0, s5);
	} else {
		a.lsrv(s2, s0, s1);
		a.lslv(s3, s6, s5);
		a.orr(s2, s2, s3);
		a.lsl_imm(s3, s0, 1);
		a.lslv(s3, s3, s5);
		a.orr(s2, s2, s3);
		a.sub_imm(s3, s1, 1);
		a.lsrv(s3, s0, s3);
	}
	a.and_imm(s3, s3, 1);
	if (bits < 64)
		a.ubfx(s2, s2, 0, static_cast<uint8_t>(bits));
	if (is_rcl) {
		a.ubfx(s4, s2, static_cast<uint8_t>(bits - 1), 1);
		a.eor(s4, s4, s3);
	} else {
		a.ubfx(s4, s0, static_cast<uint8_t>(bits - 1), 1);
		a.eor(s4, s4, s6);
	}
	a.orr(s4, s4, s3, Shift::lsl, 1);
	// The store first: when it faults and runs again, CF is an input.
	write(target, s2);
	a.rmif(s4, 0, 0b0011);
	carry_inverted = false;
	if (by_cl) {
		a.cfinv();
		a.bind(skip);
		carry_inverted = true;
	}
}

void BlockTranslator::multiply(const Instruction &instruction)
{
	if (instruction.count == 1) {
		multiply_wide(instruction);
		return;
	}
	const Operand &target = instruction.operands[0];
	const bool is64 = target.size == 8;
	const Operand &left_operand = instruction.count == 3 ? instruction.operands[1] : target;
	const Operand &right_operand = instruction.count == 3 ? instruction.operands[2] : instruction.operands[1];
	uint8_t left, right;
	if (is64) {
		left = read(left_operand, s0);
		right = read(right_operand, s1);
		a.mul(s2, left, right);
	} else {
		read_signed(left_operand, s0, 8);
		Operand right_value = right_operand;
		if (right_value.kind == OperandKind::imm)
			right_value.size = 8;
		if (right_value.kind == OperandKind::imm)
			read(right_value, s1);
		else
			read_signed(right_value, s1, 8);
		left = s0;
		right = s1;
		a.mul(s2, left, right);
	}
	if (flags_wanted(all_flags)) {
		// CF and OF: the product does not fit the destination.
		if (is64) {
			a.smulh(s3, left, right);
			a.eor(s3, s3, s2, Shift::asr, 63);
		} else {
			a.sbfx(s3, s2, 0, 32);
			a.eor(s3, s3, s2);
		}
		a.and_(a64::zr, s2, s2, is64, true);
		a.cset(s4, Cond::ne);
		a.and_(a64::zr, s3, s3, true, true);
		a.cset(s3, Cond::ne);
		a.orr(s3, s3, s3, Shift::lsl, 1);
		// Z and N from the product, as most CPUs leave them.
		a.and_(a64::zr, s2, s2, is64, true);
		a.rmif(s3, 0, 0b0011);
		carry_inverted = false;
		if (flags_wanted(PF))
			a.mov(parity_register, s2);
	}
	write(target, s2);
}

void BlockTranslator::multiply_wide(const Instruction &instruction)
{
	// mul and imul with one operand: RAX times the source into RDX:RAX (AX for 8 bits). CF and OF: the high half is not zero (mul)
	// or not the sign of the low half (imul); SF, ZF, AF and PF are undefined, and N and Z come from the low half. The source is read
	// first: it may be RAX, RDX or AH.
	const Operand &source = instruction.operands[0];
	const unsigned size = source.size;
	const bool is_signed = instruction.mnemonic == Mnemonic::imul;
	const Operand rax_operand{OperandKind::reg, static_cast<uint8_t>(size), rax};
	const Operand rdx_operand{OperandKind::reg, static_cast<uint8_t>(size), rdx};
	const uint8_t value = read(source, s1, false);
	if (size == 8) {
		const uint8_t left = host_register[rax];
		a.mul(s2, left, value);
		is_signed ? a.smulh(s3, left, value) : a.umulh(s3, left, value);
		// s4: what differs from a product that fits.
		if (is_signed)
			a.eor(s4, s3, s2, Shift::asr, 63);
		else
			a.mov(s4, s3);
	} else if (size == 4) {
		is_signed ? a.smull(s2, host_register[rax], value) : a.umull(s2, host_register[rax], value);
		a.lsr_imm(s3, s2, 32);
		if (is_signed) {
			a.sbfx(s4, s2, 0, 32);
			a.eor(s4, s4, s2);
		} else
			a.mov(s4, s3);
	} else {
		const uint8_t bits = static_cast<uint8_t>(size * 8);
		if (is_signed) {
			a.sbfx(s0, host_register[rax], 0, bits, false);
			a.sbfx(s1, value, 0, bits, false);
		} else {
			a.ubfx(s0, host_register[rax], 0, bits, false);
			if (value != s1)
				a.mov(s1, value, false);
		}
		a.mul(s2, s0, s1, false);
		if (is_signed) {
			a.sbfx(s4, s2, 0, bits, false);
			a.eor(s4, s4, s2, Shift::lsl, 0, false);
		} else
			a.lsr_imm(s4, s2, bits, false);
		if (size == 2)
			a.lsr_imm(s3, s2, 16, false);
	}
	if (flags_wanted(all_flags)) {
		a.and_(a64::zr, s4, s4, true, true);
		a.cset(s4, Cond::ne);
		a.orr(s4, s4, s4, Shift::lsl, 1);
		const uint8_t top = static_cast<uint8_t>(size >= 4 ? 0 : 32 - size * 8);
		if (top) {
			a.lsl_imm(s0, s2, top, false);
			a.and_(a64::zr, s0, s0, false, true);
		} else
			a.and_(a64::zr, s2, s2, size == 8, true);
		a.rmif(s4, 0, 0b0011);
		carry_inverted = false;
		if (flags_wanted(PF))
			a.mov(parity_register, s2);
	}
	if (size == 1) {
		// AX takes the whole product; RDX is not written.
		const Operand ax{OperandKind::reg, 2, rax};
		write(ax, s2);
		return;
	}
	write(rax_operand, s2);
	write(rdx_operand, s3);
}

Assembler::Label BlockTranslator::runtime_exit(ExitReason reason)
{
	runtime_exits.push_back({a.label(), next_address - current->length, !carry_inverted, region, reason, here()});
	return runtime_exits.back().start;
}

void BlockTranslator::call_guest_core(size_t gate_offset, const void *operation, const Operand *memory)
{
	// The core knows the flags in the form CpuState has them.
	normalize_carry();
	if (memory) {
		const Address at = address(*memory, true);
		if (at.base != address_register)
			a.mov(address_register, at.base);
	}
	uint64_t bits;
	std::memcpy(&bits, operation, 8);
	a.mov_imm(s0, bits);
	a.ldr(s5, state_register, static_cast<int64_t>(gate_offset), 8);
	a.blr(s5);
	// The gate does not keep constant_register.
	constant_valid = false;
}

// Before a store in two parts, which must write nothing when the second faults: if its bytes lie on two pages, atomic adds of zero
// ask for write access to the first byte on each, in order. Uses s5 and s6.
void BlockTranslator::probe_store(uint8_t base, unsigned size)
{
	const Assembler::Label one_page = a.label();
	a.add_imm(s6, base, size - 1);
	a.eor(s5, s6, base);
	a.lsr_imm(s5, s5, 12);
	a.cbz(s5, one_page);
	a.simd(simd::staddb_zero, a64::zr, base, a64::zr);
	a.and_imm(s6, s6, ~uint64_t(4095));
	a.simd(simd::staddb_zero, a64::zr, s6, a64::zr);
	a.bind(one_page);
}

// The same for size bytes, a power of two, without the branch: the first byte, and the last one in the operand whose address is a
// multiple of size. When there is a second page, that is where it starts. Uses s6.
void BlockTranslator::probe_vector_store(uint8_t base, unsigned size)
{
	a.simd(simd::staddb_zero, a64::zr, base, a64::zr);
	if (size == 1)
		return;
	a.add_imm(s6, base, size - 1);
	a.and_imm(s6, s6, ~uint64_t(size - 1));
	a.simd(simd::staddb_zero, a64::zr, s6, a64::zr);
}

void BlockTranslator::x87_memory(uint8_t reg, uint8_t base, unsigned offset, unsigned size, bool store, bool order)
{
	if (order && options.ordering == MemoryOrdering::rcpc) {
		if (offset)
			a.add_imm(s6, base, offset);
		ordered_access(reg, offset ? s6 : base, size, store);
		return;
	}
	if (order && store)
		a.dmb(a64::Barrier::ishst);
	if (store)
		a.str(reg, base, offset, size);
	else
		a.ldr(reg, base, offset, size);
	if (order && !store)
		a.dmb(a64::Barrier::ishld);
	++(order ? stats.barriers : stats.plain_accesses);
}

void BlockTranslator::x87_region_call(uint64_t operation, uint8_t base, Assembler::Label fault)
{
	// The operand's address first: base may be one of the registers the arguments go into.
	if (base != a64::zr && base != 2)
		a.mov(2, base);
	a.mov(0, state_register);
	a.mov_imm(1, operation);
	a.ldr(address_register, state_register, state_offset::x87_core, 8);
	a.blr(address_register);
	a.cbnz(0, fault, false);
}

void BlockTranslator::x87_inline(const Instruction &instruction, uint64_t operation)
{
	const Mnemonic mnemonic = instruction.mnemonic;
	const Operand &operand = instruction.operands[0];
	const bool memory = operand.kind == OperandKind::mem;
	const bool constant = mnemonic == Mnemonic::fld1 || mnemonic == Mnemonic::fldz;
	const bool push = mnemonic == Mnemonic::fld || constant;
	const bool store = mnemonic == Mnemonic::fst || mnemonic == Mnemonic::fstp;
	// Nothing here sets NZCV, and none of these reads the flags in the core: C can stay as it is, and a pending exception's exit
	// inverts it when it must.
	const bool order = memory && ordered(operand);
	const uint8_t base = memory ? address(operand, true).base : a64::zr;
	const CoreCall call{a.label(), a.label(), runtime_exit(ExitReason::x87), operation, base, region, constant_valid, constant_value,
		here()};
	core_calls.push_back(call);

	constexpr uint8_t status = s0, tags = s1, top = s2, significand = s3, exponent = s4;
	// The physical register of ST(i), while top holds TOP; i = 7 is the one a push takes.
	const auto slot = [&](uint8_t into, unsigned i) {
		a.add_imm(into, top, i, false, false);
		a.and_imm(into, into, 7, false);
	};
	const auto at = [&](uint8_t into, uint8_t physical) { a.add(into, state_register, physical, Shift::lsl, 4); };
	const auto read = [&](uint8_t from) {
		a.ldr(significand, from, state_offset::x87_st, 8);
		a.ldr(exponent, from, state_offset::x87_st + 8, 2);
	};
	const auto write = [&](uint8_t to) {
		a.str(significand, to, state_offset::x87_st, 8);
		a.str(exponent, to, state_offset::x87_st + 8, 2);
	};
	// C1 clear, and TOP = top where it moved. The core has nothing else to change here: ES says no exception is pending.
	const auto finish = [&](bool moved) {
		if (moved) {
			a.str(top, state_register, state_offset::x87_top, 1);
			a.bfi(status, top, 11, 3, false);
		}
		a.and_imm(status, status, 0xfffffdff, false);
		a.str(status, state_register, state_offset::x87_status, 2);
	};
	a.ldr(status, state_register, state_offset::x87_status, 2);
	a.ldr(tags, state_register, state_offset::x87_tags, 1);
	a.ldr(top, state_register, state_offset::x87_top, 1);

	if (push) {
		// Bit 0 of s5: ES, a full register below TOP, or an empty source.
		if (!memory && !constant)
			slot(address_register, operand.reg);
		slot(top, 7);
		a.lsrv(s5, tags, top, false);
		a.orr(s5, s5, status, Shift::lsr, 7, false);
		if (!memory && !constant) {
			a.lsrv(s6, tags, address_register, false);
			a.orn(s5, s5, s6, false);
		}
		a.and_imm(s5, s5, 1, false);
		a.cbnz(s5, call.start, false);
		if (constant) {
			a.mov_imm(significand, mnemonic == Mnemonic::fld1 ? uint64_t(1) << 63 : 0);
			a.mov_imm(exponent, mnemonic == Mnemonic::fld1 ? 0x3fff : 0);
		} else if (!memory) {
			at(s6, address_register);
			read(s6);
		} else if (operand.size == 10) {
			x87_memory(significand, base, 0, 8, false, order);
			x87_memory(exponent, base, 8, 2, false, order);
		} else {
			// A normal number of the narrow format: its exponent field is neither all zeros nor all ones, which the core takes.
			const bool wide = operand.size == 8;
			const uint8_t field = wide ? 11 : 8, fraction = wide ? 52 : 23;
			x87_memory(significand, base, 0, operand.size, false, order);
			a.ubfx(exponent, significand, fraction, field);
			a.add_imm(s5, exponent, 1, false, false);
			a.and_imm(s5, s5, (1u << field) - 2, false);
			a.cbz(s5, call.start, false);
			a.mov_imm(s5, wide ? 16383 - 1023 : 16383 - 127);
			a.add(exponent, exponent, s5, Shift::lsl, 0, false);
			a.ubfx(s5, significand, static_cast<uint8_t>(fraction + field), 1);
			a.bfi(exponent, s5, 15, 1, false);
			a.lsl_imm(significand, significand, static_cast<uint8_t>(63 - fraction));
			a.orr_imm(significand, significand, uint64_t(1) << 63);
		}
		at(s6, top);
		write(s6);
		a.mov_imm(s5, 1);
		a.lslv(s5, s5, top, false);
		a.orr(tags, tags, s5, Shift::lsl, 0, false);
		a.str(tags, state_register, state_offset::x87_tags, 1);
		finish(true);
	} else {
		const bool exchange = mnemonic == Mnemonic::fxch;
		a.lsrv(s5, tags, top, false);
		if (!memory)
			slot(address_register, operand.reg);
		if (exchange) {
			a.lsrv(s6, tags, address_register, false);
			a.and_(s5, s5, s6, false);
		}
		// Bit 0 of s5: ES or an empty source.
		a.lsr_imm(s6, status, 7, false);
		a.orn(s5, s6, s5, false);
		a.and_imm(s5, s5, 1, false);
		a.cbnz(s5, call.start, false);
		at(s6, top);
		read(s6);
		if (memory) {
			probe_store(base, 10);
			x87_memory(significand, base, 0, 8, true, order);
			x87_memory(exponent, base, 8, 2, true, order);
		} else if (exchange) {
			at(address_register, address_register);
			a.ldr(s5, address_register, state_offset::x87_st, 8);
			a.str(s5, s6, state_offset::x87_st, 8);
			a.ldr(s5, address_register, state_offset::x87_st + 8, 2);
			a.str(s5, s6, state_offset::x87_st + 8, 2);
			write(address_register);
		} else {
			a.mov_imm(s5, 1);
			a.lslv(s5, s5, address_register, false);
			a.orr(tags, tags, s5, Shift::lsl, 0, false);
			at(address_register, address_register);
			write(address_register);
		}
		if (mnemonic == Mnemonic::fstp) {
			a.mov_imm(s5, 1);
			a.lslv(s5, s5, top, false);
			a.orn(s5, a64::zr, s5, false);
			a.and_(tags, tags, s5, false);
			slot(top, 1);
		}
		if (store)
			a.str(tags, state_register, state_offset::x87_tags, 1);
		finish(mnemonic == Mnemonic::fstp);
	}
	a.bind(call.back);
}

void BlockTranslator::x87(const Instruction &instruction)
{
	const X87Operation operation = x87_operation(instruction);
	uint64_t bits;
	std::memcpy(&bits, &operation, 8);
	const bool memory = operation.kind == OperandKind::mem;
	if (x87_moves(instruction)) {
		x87_inline(instruction, bits);
		return;
	}
	if (region) {
		const uint8_t base = memory ? address(instruction.operands[0], true).base : a64::zr;
		x87_region_call(bits, base, runtime_exit(ExitReason::x87));
		constant_valid = false;
		return;
	}
	call_guest_core(state_offset::x87_gate, &operation, memory ? &instruction.operands[0] : nullptr);
	a.cbnz(s0, runtime_exit(ExitReason::x87), false);
}

X87Run BlockTranslator::plan_x87_run(std::span<const Instruction> instructions, size_t first, size_t most) const
{
	X87Run run;
	if (options.x87_runs == X87Runs::none)
		return run;
	while (run.length < most && first + run.length < instructions.size() && run.add(instructions[first + run.length], first + run.length)) {
	}
	if (options.x87_runs == X87Runs::paying && !run.arithmetic)
		return {};
	return run;
}

// The fast form of the instructions of run, which start at first: false when they do not fit the host's registers, and nothing emitted.
// It goes on after them at done, or at slow with the guest's state as it was at the start, for the other form to run them from there:
// when the registers they use are not full or empty as counted on, FCW rounds another way than to nearest or unmasks an exception, one is
// pending, or a value on the way is not a normal number well inside the exponent's range. So nothing is written to memory or to
// CpuState::x87 before the last test. An unmasked exception would have to stop the run before the next operand is read, which may fault.
bool BlockTranslator::x87_run(std::span<const Instruction> instructions, size_t first, X87Run &run, Assembler::Label slow,
	Assembler::Label done)
{
	uint32_t free = 1u << adjust_register;
	for (uint8_t reg = 0; reg < 16; ++reg)
		if (reg != rsp)
			free |= 1u << host_register[reg];
	for (size_t i = first; i < first + run.length; ++i)
		for (const uint8_t reg : {instructions[i].operands[0].base, instructions[i].operands[0].index})
			if (instructions[i].operands[0].kind == OperandKind::mem && reg != no_register)
				free &= ~(1u << host_register[reg]);
	run.finish();
	if (!run.allocate(free))
		return false;

	constexpr uint8_t t0 = address_register, t1 = s5, t2 = s6;
	constexpr uint64_t top_bit = uint64_t(1) << 63;
	const auto load = [&](uint8_t into, size_t from, unsigned size) { a.ldr(into, state_register, static_cast<int64_t>(from), size); };
	const auto store = [&](uint8_t reg, size_t to, unsigned size) { a.str(reg, state_register, static_cast<int64_t>(to), size); };
	const auto gprs = [&](bool save) {
		for (uint8_t reg = 0; reg < 16; ++reg) {
			if (!(run.taken >> host_register[reg] & 1))
				continue;
			const int16_t offset = int16_t(state_offset::gpr + 8 * reg);
			if (reg < 15 && (run.taken >> host_register[reg + 1] & 1)) {
				if (save)
					a.stp(host_register[reg], host_register[reg + 1], state_register, offset);
				else
					a.ldp(host_register[reg], host_register[reg + 1], state_register, offset);
				++reg;
			} else if (save)
				a.str(host_register[reg], state_register, offset, 8);
			else
				a.ldr(host_register[reg], state_register, offset, 8);
		}
		if (run.taken >> adjust_register & 1) {
			if (save)
				store(adjust_register, state_offset::adjust_source, 8);
			else
				load(adjust_register, state_offset::adjust_source, 8);
		}
	};
	// CpuState + 16 times the register in a slot.
	const auto slot = [&](uint8_t into, unsigned number) {
		uint8_t physical = run_top;
		if (number) {
			a.add_imm(into, run_top, number, false, false);
			a.and_imm(into, into, 7, false);
			physical = into;
		}
		a.add(into, state_register, physical, Shift::lsl, 4);
	};

	// What the run counts on, without touching the flags.
	load(run_top, state_offset::x87_top, 1);
	load(t0, state_offset::x87_tags, 1);
	a.orr(t0, t0, t0, Shift::lsl, 8, false);
	a.lsrv(t0, t0, run_top, false);
	const uint32_t needs = run.needs_full | run.needs_empty;
	if (!a.and_imm(t0, t0, needs, false)) {
		a.mov_imm(t1, needs, false);
		a.and_(t0, t0, t1, false);
	}
	if (run.needs_full && !a.eor_imm(t0, t0, run.needs_full, false)) {
		a.mov_imm(t1, run.needs_full, false);
		a.eor(t0, t0, t1, Shift::lsl, 0, false);
	}
	load(t1, state_offset::x87_control, 2);
	a.ubfx(run_half_low, t1, 8, 2, false);
	a.mov_imm(t2, 0xc3f, false);
	a.and_(t1, t1, t2, false);
	a.eor_imm(t1, t1, 0x3f, false);
	a.orr(t0, t0, t1, Shift::lsl, 0, false);
	load(t1, state_offset::x87_status, 2);
	a.and_imm(t1, t1, 0x80, false);
	a.orr(t0, t0, t1, Shift::lsl, 0, false);
	a.cbnz(t0, slow, false);

	const Assembler::Label back = a.label();
	a.mrs_nzcv(t0);
	a.stp(t0, parity_register, state_register, int16_t(state_offset::nzcv));
	gprs(true);
	a.add(t0, state_register, run_half_low, Shift::lsl, 5);
	a.add_imm(t0, t0, static_cast<uint32_t>(state_offset::x87_rounding));
	a.ldp(run_half_low, run_half_high, t0, 0);
	a.ldp(run_keep, run_last, t0, 16);
	a.mov_imm(run_unusual, 0);
	a.mov_imm(run_inexact, 0);

	const Instruction *const before = current;
	const uint64_t next_before = next_address;
	const size_t last = first + run.length - 1;
	size_t at = first;
	next_address += instructions[first].length;
	const auto go_to = [&](size_t instruction) {
		for (; at < instruction; ++at)
			next_address += instructions[at + 1].length;
		current = &instructions[at];
		mark(here());
	};
	restart = back;
	const X87Run::Step *stored = nullptr;
	for (const X87Run::Step &step : run.steps) {
		if (step.action == X87Run::Action::store) {
			stored = &step;
			if (instructions[step.instruction].operands[0].size == 10)
				a.orr(step.scratch[0], run.at(step.first).exponent, run.at(step.first).exponent, Shift::lsr, 48);
			else
				x87_narrow(step.scratch[0], run.at(step.first), instructions[step.instruction].operands[0].size, back);
			continue;
		}
		const X87Run::Value &value = run.at(step.result);
		const uint8_t significand = value.significand, exponent = value.exponent;
		switch (step.action) {
		case X87Run::Action::enter:
			slot(t0, static_cast<unsigned>(value.slot));
			a.ldr(significand, t0, state_offset::x87_st, 8);
			a.ldrs(exponent, t0, state_offset::x87_st + 8, 2, true);
			a.and_imm(exponent, exponent, top_bit | 0x7fff);
			break;
		case X87Run::Action::check:
			x87_in_range(exponent);
			a.asr_imm(t0, significand, 63);
			a.orn(run_unusual, run_unusual, t0);
			break;
		case X87Run::Action::load: {
			go_to(step.instruction);
			const Operand &operand = current->operands[0];
			const bool order = ordered(operand);
			const uint8_t base = address(operand, true).base;
			if (operand.size == 10) {
				// The exponent last: base may be t0, but neither of the value's registers.
				x87_memory(significand, base, 0, 8, false, order);
				x87_memory(exponent, base, 8, 2, false, order);
				a.sbfx(exponent, exponent, 0, 16);
				a.and_imm(exponent, exponent, top_bit | 0x7fff);
				break;
			}
			// A normal number of the narrow format: its exponent field is neither all zeros nor all ones.
			const bool wide = operand.size == 8;
			const uint8_t field = wide ? 11 : 8;
			const uint32_t bias = wide ? 16383 - 1023 : 16383 - 127;
			x87_memory(significand, base, 0, operand.size, false, order);
			if (!wide)
				a.lsl_imm(significand, significand, 32);
			a.asr_imm(exponent, significand, static_cast<uint8_t>(63 - field));
			a.and_imm(exponent, exponent, top_bit | ((1u << field) - 1));
			a.add_imm(t0, exponent, 1);
			a.and_imm(t0, t0, (1u << field) - 2);
			a.cbz(t0, back);
			a.add_imm(exponent, exponent, bias >> 12, true);
			a.add_imm(exponent, exponent, bias & 0xfff);
			a.lsl_imm(significand, significand, field);
			a.orr_imm(significand, significand, top_bit);
			break;
		}
		case X87Run::Action::constant:
			a.mov_imm(significand, value.zero ? 0 : top_bit);
			a.mov_imm(exponent, value.zero ? 0 : 0x3fff);
			break;
		case X87Run::Action::change_sign: case X87Run::Action::clear_sign:
			a.mov(significand, run.at(step.first).significand);
			if (step.action == X87Run::Action::change_sign)
				a.eor_imm(exponent, run.at(step.first).exponent, top_bit);
			else
				a.and_imm(exponent, run.at(step.first).exponent, ~top_bit);
			break;
		case X87Run::Action::add: case X87Run::Action::multiply:
			x87_arithmetic(run, step, run.rounds_last && step.instruction == last);
			break;
		case X87Run::Action::store: break;
		}
	}
	a.and_imm(t0, run_unusual, 0x7fffffffffffc000);
	a.cbnz(t0, back);
	if (stored) {
		// C1 stays in t2: only the second part of 80 bits, which leaves it clear, needs that register.
		go_to(stored->instruction);
		const Operand &operand = current->operands[0];
		const bool order = ordered(operand);
		const uint8_t base = address(operand, true).base;
		if (operand.size == 10) {
			probe_store(base, 10);
			x87_memory(run.at(stored->first).significand, base, 0, 8, true, order);
			x87_memory(stored->scratch[0], base, 8, 2, true, order);
		} else
			x87_memory(stored->scratch[0], base, 0, operand.size, true, order);
	}
	restart.reset();
	current = before;
	next_address = next_before;
	for (unsigned number = 0; number < 8; ++number) {
		if (run.contents[number] < 0 || run.at(run.contents[number]).slot == static_cast<int>(number))
			continue;
		const X87Run::Value &value = run.at(run.contents[number]);
		slot(t0, number);
		a.str(value.significand, t0, state_offset::x87_st, 8);
		a.orr(t1, value.exponent, value.exponent, Shift::lsr, 48);
		a.str(t1, t0, state_offset::x87_st + 8, 2);
	}
	const uint32_t set = run.full & ~run.needs_full, clear = run.empty & ~run.needs_empty;
	if (set | clear) {
		load(t0, state_offset::x87_tags, 1);
		for (const uint32_t slots : {set, clear}) {
			if (!slots)
				continue;
			a.mov_imm(t1, slots * 0x101);
			a.lslv(t1, t1, run_top);
			a.lsr_imm(t1, t1, 8);
			if (slots == set)
				a.orr(t0, t0, t1);
			else
				a.bic(t0, t0, t1);
		}
		store(t0, state_offset::x87_tags, 1);
	}
	load(t0, state_offset::x87_status, 2);
	a.and_imm(t0, t0, 0xfffffdff, false);
	if (run.arithmetic) {
		// PE, which stays set, and C1.
		a.sub_imm(a64::zr, run_inexact, 0, false, true, true);
		a.cset(t1, Cond::ne);
		a.orr(t0, t0, t1, Shift::lsl, 5, false);
	}
	if (run.rounds_last)
		a.orr(t0, t0, t2, Shift::lsl, 9, false);
	if (run.top) {
		a.add_imm(t1, run_top, run.top, false, false);
		a.and_imm(t1, t1, 7, false);
		store(t1, state_offset::x87_top, 1);
		a.bfi(t0, t1, 11, 3, false);
	}
	store(t0, state_offset::x87_status, 2);
	const auto restore = [&](bool flags) {
		gprs(false);
		a.ldp(t0, parity_register, state_register, int16_t(state_offset::nzcv));
		if (flags)
			a.msr_nzcv(t0);
	};
	restore(live_after != 0);
	a.b(done);
	a.bind(back);
	restore(true);
	return true;
}

// Bits 14 to 62 of run_unusual are set for good when exponent is not within 0x2000 of 0x4000: an exponent the run goes on with neither
// overflows nor underflows, and the sum or difference of two stays clear of the sign.
void BlockTranslator::x87_in_range(uint8_t exponent)
{
	a.sub_imm(address_register, exponent, 2, true);
	a.orr(run_unusual, run_unusual, address_register);
}

// A normal value as a double or a single in into, to nearest, for a result that is normal there too; what it dropped goes to run_inexact
// and C1 to s6. An exponent the narrow format has not, or its largest one, which rounding could carry out of, goes back.
void BlockTranslator::x87_narrow(uint8_t into, const X87Run::Value &value, unsigned size, Assembler::Label back)
{
	const bool wide = size == 8;
	const uint8_t field = wide ? 11 : 8, dropped = wide ? 11 : 40, fraction = static_cast<uint8_t>(63 - dropped);
	const uint32_t bias = wide ? 16383 - 1023 : 16383 - 127, largest = (1u << field) - 3;
	constexpr uint8_t t0 = address_register, t1 = s5, t2 = s6;
	a.ubfx(t0, value.exponent, 0, 15);
	a.sub_imm(t0, t0, bias >> 12, true);
	a.sub_imm(t0, t0, bias & 0xfff);
	a.sub_imm(t1, t0, 1);
	a.sub_imm(a64::zr, t1, largest, false, true, true);
	a.b(Cond::cs, back);
	// Half a unit less one, and one more when the last bit kept is set.
	a.ubfx(t1, value.significand, dropped, 1);
	a.mov_imm(t2, (uint64_t(1) << (dropped - 1)) - 1);
	a.add(t1, t1, t2);
	a.add(into, value.significand, t1, Shift::lsl, 0, true, true);
	a.adc(t0, t0, a64::zr);
	a.lsl_imm(t1, value.significand, static_cast<uint8_t>(64 - dropped));
	a.orr(run_inexact, run_inexact, t1);
	a.eor(t1, into, value.significand);
	a.lsr_imm(t1, t1, dropped);
	a.sub_imm(a64::zr, t1, 0, false, true, true);
	a.cset(t2, Cond::ne);
	a.ubfx(into, into, dropped, fraction);
	a.bfi(into, t0, fraction, field);
	a.lsr_imm(t0, value.exponent, 63);
	a.bfi(into, t0, static_cast<uint8_t>(fraction + field), 1);
}

// The result of short_arithmetic in x87.cpp, for operands known to be normal, with what it leaves to the core added to run_unusual.
void BlockTranslator::x87_arithmetic(const X87Run &run, const X87Run::Step &step, bool last)
{
	constexpr uint8_t t0 = address_register, t1 = s5, t2 = s6;
	constexpr uint64_t top_bit = uint64_t(1) << 63;
	const X87Run::Value &first = run.at(step.first), &second = run.at(step.second), &result = run.at(step.result);
	const uint8_t significand = result.significand, exponent = result.exponent;
	// The result before rounding is high:low with bit 127 set.
	constexpr uint8_t high = t1, low = t2;
	if (step.action == X87Run::Action::multiply) {
		a.mul(low, first.significand, second.significand);
		a.umulh(high, first.significand, second.significand);
		a.add(exponent, first.exponent, second.exponent);
		// Twice the product when its top bit is clear, which C is not then.
		a.add(t0, low, low, Shift::lsl, 0, true, true);
		a.adc(significand, high, high, true, true);
		a.csel(high, high, significand, Cond::cs);
		a.csel(low, low, t0, Cond::cs);
		a.mov_imm(t0, static_cast<uint64_t>(-16383));
		a.adc(exponent, exponent, t0);
	} else {
		const uint8_t larger = step.scratch[0], smaller = step.scratch[1], signs = step.scratch[2];
		uint8_t first_exponent = first.exponent, second_exponent = second.exponent;
		if (step.negate_first || step.negate_second) {
			uint8_t &negated = step.negate_first ? first_exponent : second_exponent;
			a.eor_imm(t2, negated, top_bit);
			negated = t2;
		}
		a.ubfx(t0, first_exponent, 0, 15);
		a.ubfx(t1, second_exponent, 0, 15);
		a.sub(a64::zr, first.significand, second.significand, Shift::lsl, 0, true, true);
		a.sbc(a64::zr, t0, t1, true, true);
		a.sub(t0, t0, t1);
		a.csneg(t0, t0, t0, Cond::cs);
		a.csel(larger, first.significand, second.significand, Cond::cs);
		a.csel(smaller, second.significand, first.significand, Cond::cs);
		a.eor(signs, first_exponent, second_exponent);
		a.csel(exponent, first_exponent, second_exponent, Cond::cs);
		// More than 63 bits apart: bit 14 or above. Closer, the smaller one shifted into place is exact.
		a.orr(run_unusual, run_unusual, t0, Shift::lsl, 8);
		a.lsrv(high, smaller, t0);
		a.orn(t0, a64::zr, t0);
		a.lsl_imm(smaller, smaller, 1);
		a.lslv(low, smaller, t0);
		const Assembler::Label subtract = a.label(), round = a.label();
		a.tbnz(signs, 63, subtract);
		a.add(high, larger, high, Shift::lsl, 0, true, true);
		a.b(Cond::cc, round);
		// The bit shifted out is zero, that close together.
		a.extr(low, high, low, 1);
		a.lsr_imm(high, high, 1);
		a.orr_imm(high, high, top_bit);
		a.add_imm(exponent, exponent, 1);
		a.b(round);
		a.bind(subtract);
		a.sub(low, a64::zr, low, Shift::lsl, 0, true, true);
		a.sbc(high, larger, high);
		// 64 leading zeros or more, zero among them: bit 14.
		a.clz(t0, high);
		a.orr(run_unusual, run_unusual, t0, Shift::lsl, 8);
		a.sub(exponent, exponent, t0);
		a.lslv(high, high, t0);
		a.lsr_imm(larger, low, 1);
		a.lslv(low, low, t0);
		a.orn(t0, a64::zr, t0);
		a.lsrv(larger, larger, t0);
		a.orr(high, high, larger);
		a.bind(round);
	}
	// To nearest, a tie to even: half a unit less one, and one more when the last bit kept is set.
	a.and_(t0, high, run_last);
	a.sub(a64::zr, t0, run_last, Shift::lsl, 0, true, true);
	a.adc(a64::zr, low, run_half_low, true, true);
	a.adc(significand, high, run_half_high, true, true);
	a.adc(exponent, exponent, a64::zr);
	a.and_(significand, significand, run_keep);
	a.orr_imm(significand, significand, top_bit);
	a.bic(t0, high, run_keep);
	a.orr(t0, t0, low);
	a.orr(run_inexact, run_inexact, t0);
	x87_in_range(exponent);
	if (last) {
		// C1, in t2 for the end of the run: rounded away from zero.
		a.and_(high, high, run_keep);
		a.sub(a64::zr, high, significand, Shift::lsl, 0, true, true);
		a.cset(t2, Cond::ne);
	}
}

void BlockTranslator::string_compare(const Instruction &instruction)
{
	const StringCompare operation = string_compare_operation(instruction);
	const auto stored = [](uint8_t xmm) { return static_cast<int64_t>(state_offset::xmm + 16 * xmm); };
	a.str_v(operation.first, state_register, stored(operation.first), 16);
	const bool memory = operation.second == no_register;
	if (!memory)
		a.str_v(operation.second, state_register, stored(operation.second), 16);
	call_guest_core(state_offset::string_compare_gate, &operation, memory ? &instruction.operands[1] : nullptr);
	if (operation.mnemonic == Mnemonic::pcmpestrm || operation.mnemonic == Mnemonic::pcmpistrm)
		a.ldr_v(0, state_register, stored(0), 16);
}

void BlockTranslator::divide(const Instruction &instruction)
{
	// div and idiv. The inline code finishes the common case: a dividend that fits the host's divide (RDX zero or the sign of RAX
	// at 64 bits) and a divisor that is neither zero nor, for idiv, -1, with a quotient checked to fit. Anything else goes to the
	// runtime, which divides in 128 bits or stops with #DE (FaultKind::divide_by_zero, divide_overflow). Every flag is undefined: NZCV, PF and AF are
	// left as they were, so a #DE shows those of the instruction before.
	const Operand &source = instruction.operands[0];
	const unsigned size = source.size;
	const bool is_signed = instruction.mnemonic == Mnemonic::idiv;
	const uint8_t value = read(source, s1, false);
	const Assembler::Label slow = runtime_exit();
	const uint8_t rax_host = host_register[rax], rdx_host = host_register[rdx];
	if (size == 8) {
		if (is_signed) {
			a.eor(s3, rdx_host, rax_host, Shift::asr, 63);
			a.cbnz(s3, slow);
			a.add_imm(s3, value, 1);
			a.cbz(s3, slow);
		} else
			a.cbnz(rdx_host, slow);
		a.cbz(value, slow);
		is_signed ? a.sdiv(s2, rax_host, value) : a.udiv(s2, rax_host, value);
		a.msub(rdx_host, s2, value, rax_host);
		a.mov(rax_host, s2);
		return;
	}
	const uint8_t bits = static_cast<uint8_t>(size * 8);
	// The dividend in s3: EDX:EAX in 64 bits, DX:AX or AX in 32, sign-extended for idiv; the divisor in s1, extended alike.
	const bool wide = size == 4;
	if (size == 4) {
		a.mov(s3, rax_host, false);
		a.orr(s3, s3, rdx_host, Shift::lsl, 32);
	} else if (size == 2) {
		a.ubfx(s3, rax_host, 0, 16, false);
		a.bfi(s3, rdx_host, 16, 16, false);
	} else if (is_signed)
		a.sbfx(s3, rax_host, 0, 16, false);
	else
		a.ubfx(s3, rax_host, 0, 16, false);
	if (is_signed)
		a.sbfx(s1, value, 0, bits, wide);
	else if (size == 4)
		a.mov(s1, value, false);
	else
		a.ubfx(s1, value, 0, bits, false);
	a.cbz(s1, slow, wide);
	is_signed ? a.sdiv(s2, s3, s1, wide) : a.udiv(s2, s3, s1, wide);
	// The quotient must fit the width: unsigned, nothing above it; signed, its sign extension.
	if (is_signed) {
		a.sbfx(s4, s2, 0, bits, wide);
		a.eor(s4, s4, s2, Shift::lsl, 0, wide);
		a.cbnz(s4, slow, wide);
	} else {
		a.lsr_imm(s4, s2, bits, wide);
		a.cbnz(s4, slow, wide);
	}
	a.msub(s4, s2, s1, s3, wide);
	if (size == 4) {
		a.mov(rax_host, s2, false);
		a.mov(rdx_host, s4, false);
	} else if (size == 2) {
		a.bfi(rax_host, s2, 0, 16);
		a.bfi(rdx_host, s4, 0, 16);
	} else {
		// AL the quotient, AH the remainder.
		a.bfi(rax_host, s2, 0, 8);
		a.bfi(rax_host, s4, 8, 8);
	}
}

void BlockTranslator::byte_access(uint8_t reg, uint8_t base, bool store, const Operand &memory)
{
	if (!ordered(memory)) {
		store ? a.str(reg, base, 0, 1) : a.ldr(reg, base, 0, 1);
		++stats.plain_accesses;
	} else if (options.ordering == MemoryOrdering::rcpc)
		ordered_access(reg, base, 1, store);
	else if (store) {
		a.dmb(a64::Barrier::ishst);
		a.str(reg, base, 0, 1);
		++stats.barriers;
	} else {
		a.ldr(reg, base, 0, 1);
		a.dmb(a64::Barrier::ishld);
		++stats.barriers;
	}
}

void BlockTranslator::bit_test(const Instruction &instruction)
{
	// bt, bts, btr and btc. CF is the bit, set alone (rmif) so that ZF stays; OF, SF, AF and PF are undefined and left. On a
	// register both index forms take the index modulo the width. On memory an immediate does too, while a register index is signed and
	// addresses a bit string: the operand's address plus the index over 8, bit index modulo 8. Both memory forms work on that one
	// byte, which holds the same bit as the word x86 reads; lock makes it an LSE atomic (ldsetal, ldclral, ldeoral).
	const Operand &target = instruction.operands[0];
	const Operand &index = instruction.operands[1];
	const Mnemonic mnemonic = instruction.mnemonic;
	const unsigned size = target.size, bits = size * 8;
	const bool want_carry = flags_wanted(CF);
	auto set_carry = [&](uint8_t shifted) {
		// shifted holds CF in bit 0; rotated left by one it is the C bit of rmif's four.
		if (!want_carry)
			return;
		a.rmif(shifted, 63, 0b0010);
		carry_inverted = false;
	};
	if (target.kind == OperandKind::reg) {
		const uint8_t reg = host_register[target.reg];
		if (index.kind == OperandKind::imm) {
			const unsigned bit = static_cast<unsigned>(index.value) & (bits - 1);
			if (want_carry) {
				a.lsr_imm(s2, reg, static_cast<uint8_t>(bit));
				set_carry(s2);
			}
			// The 16-bit forms keep the bits above, which a 64-bit operation on a bit below 16 does; the 32-bit ones clear them.
			const bool is64 = size != 4;
			const uint64_t mask = uint64_t(1) << bit;
			switch (mnemonic) {
			case Mnemonic::bts: a.orr_imm(reg, reg, mask, is64); break;
			case Mnemonic::btr: a.and_imm(reg, reg, is64 ? ~mask : ~mask & 0xffffffffu, is64); break;
			case Mnemonic::btc: a.eor_imm(reg, reg, mask, is64); break;
			default: break;
			}
			return;
		}
		a.and_imm(s1, host_register[index.reg], bits - 1, false);
		if (want_carry) {
			a.lsrv(s2, reg, s1);
			set_carry(s2);
		}
		if (mnemonic == Mnemonic::bt)
			return;
		a.mov_imm(s3, 1);
		a.lslv(s3, s3, s1);
		switch (mnemonic) {
		case Mnemonic::bts: a.orr(s2, reg, s3); break;
		case Mnemonic::btr: a.emit(0x8a200000u | uint32_t(s3) << 16 | uint32_t(reg) << 5 | s2); break; // bic
		default: a.eor(s2, reg, s3); break;
		}
		write(target, s2);
		return;
	}
	// The byte's address in x16 and the bit in it in s1.
	const Address at = address(target, true);
	if (index.kind == OperandKind::imm) {
		const unsigned bit = static_cast<unsigned>(index.value) & (bits - 1);
		if (bit >> 3)
			a.add_imm(address_register, at.base, bit >> 3);
		else if (at.base != address_register)
			a.mov(address_register, at.base);
		a.mov_imm(s1, bit & 7);
	} else {
		const uint8_t value = host_register[index.reg];
		if (size == 8)
			a.mov(s1, value);
		else
			a.sbfx(s1, value, 0, static_cast<uint8_t>(bits));
		a.add(address_register, at.base, s1, Shift::asr, 3);
		a.and_imm(s1, s1, 7);
	}
	if (instruction.lock) {
		a.mov_imm(s3, 1);
		a.lslv(s3, s3, s1);
		switch (mnemonic) {
		case Mnemonic::bts: a.ldsetal(s3, s2, address_register, 1); break;
		case Mnemonic::btr: a.ldclral(s3, s2, address_register, 1); break;
		default: a.ldeoral(s3, s2, address_register, 1); break;
		}
		if (want_carry) {
			a.lsrv(s2, s2, s1);
			set_carry(s2);
		}
		return;
	}
	byte_access(s2, address_register, false, target);
	if (want_carry) {
		a.lsrv(s4, s2, s1);
		set_carry(s4);
	}
	if (mnemonic == Mnemonic::bt)
		return;
	a.mov_imm(s3, 1);
	a.lslv(s3, s3, s1);
	switch (mnemonic) {
	case Mnemonic::bts: a.orr(s2, s2, s3); break;
	case Mnemonic::btr: a.emit(0x8a200000u | uint32_t(s3) << 16 | uint32_t(s2) << 5 | s2); break; // bic
	default: a.eor(s2, s2, s3); break;
	}
	byte_access(s2, address_register, true, target);
}

void BlockTranslator::bit_scan(const Instruction &instruction)
{
	// bsf and bsr: ZF set for a zero source and the destination left whole as it was (not even a 32-bit one's upper half cleared);
	// else ZF clear and the index of the lowest or highest set bit. CF, OF, SF, AF and PF are undefined (ands leaves C and V clear).
	const Operand &target = instruction.operands[0];
	const unsigned size = target.size;
	const bool is64 = size == 8;
	const uint32_t sf = is64 ? 0x80000000u : 0;
	const uint8_t value = read(instruction.operands[1], s1, false);
	if (instruction.mnemonic == Mnemonic::bsf) {
		a.emit(0x5ac00000u | sf | uint32_t(value) << 5 | s2); // rbit
		a.emit(0x5ac01000u | sf | uint32_t(s2) << 5 | s2); // clz
	} else {
		a.emit(0x5ac01000u | sf | uint32_t(value) << 5 | s2); // clz
		a.mov_imm(s3, is64 ? 63 : 31);
		a.sub(s2, s3, s2);
	}
	if (flags_wanted(all_flags)) {
		a.and_(a64::zr, value, value, true, true);
		carry_inverted = false;
	}
	const Assembler::Label zero = a.label();
	a.cbz(value, zero);
	write(target, s2);
	a.bind(zero);
}

void BlockTranslator::status_flags()
{
	normalize_carry();
	a.cset(s0, Cond::cc, true);
	a.eor(s1, parity_register, parity_register, Shift::lsr, 4, false);
	a.eor(s1, s1, s1, Shift::lsr, 2, false);
	a.eor(s1, s1, s1, Shift::lsr, 1, false);
	a.and_imm(s1, s1, 1, false);
	a.eor_imm(s1, s1, 1, false);
	a.orr(s0, s0, s1, Shift::lsl, 2);
	a.eor(s1, parity_register, adjust_register);
	a.ubfx(s1, s1, 4, 1);
	a.orr(s0, s0, s1, Shift::lsl, 4);
	a.cset(s1, Cond::eq, true);
	a.orr(s0, s0, s1, Shift::lsl, 6);
	a.cset(s1, Cond::mi, true);
	a.orr(s0, s0, s1, Shift::lsl, 7);
}

void BlockTranslator::flags_to_stack()
{
	// pushfq: CF, PF, AF, ZF, SF and OF from the lazy form, DF, AC and ID from CpuState, and bits 1 and 9 (IF) set, as a Windows
	// thread sees.
	status_flags();
	a.cset(s1, Cond::vs, true);
	a.orr(s0, s0, s1, Shift::lsl, 11);
	a.ldr(s1, state_register, state_offset::direction, 4);
	a.orr(s0, s0, s1, Shift::lsl, 10);
	a.ldr(s1, state_register, state_offset::rflags_system, 8);
	a.orr(s0, s0, s1);
	a.orr_imm(s0, s0, 0x2);
	a.orr_imm(s0, s0, 0x200);
	push_value(s0);
}

void BlockTranslator::flags_from_stack()
{
	// popfq: the six status flags into NZCV (C inverted) and the parity and adjust sources, DF, AC and ID into CpuState. TF is
	// dropped: x86 raises a single-step exception after the next instruction, which is not done. IF and the others are not kept.
	pop_value(s0);
	a.ubfx(s1, s0, 7, 1);
	a.lsl_imm(s1, s1, 31);
	a.ubfx(s2, s0, 6, 1);
	a.orr(s1, s1, s2, Shift::lsl, 30);
	a.ubfx(s2, s0, 0, 1);
	a.eor_imm(s2, s2, 1);
	a.orr(s1, s1, s2, Shift::lsl, 29);
	a.ubfx(s2, s0, 11, 1);
	a.orr(s1, s1, s2, Shift::lsl, 28);
	a.msr_nzcv(s1);
	carry_inverted = true;
	a.ubfx(s2, s0, 2, 1);
	a.eor_imm(parity_register, s2, 1);
	a.ubfx(s2, s0, 4, 1);
	a.eor(adjust_register, parity_register, s2, Shift::lsl, 4);
	a.ubfx(s2, s0, 10, 1);
	a.str(s2, state_register, state_offset::direction, 4);
	a.mov_imm(s2, (uint64_t(1) << 18) | (uint64_t(1) << 21));
	a.and_(s2, s0, s2);
	a.str(s2, state_register, state_offset::rflags_system, 8);
}

void BlockTranslator::flags_to_ah()
{
	// lahf: AH is the low byte of RFLAGS, whose bit 1 is always set.
	status_flags();
	a.orr_imm(s0, s0, 0x2);
	a.bfi(host_register[rax], s0, 8, 8);
}

void BlockTranslator::flags_from_ah()
{
	// sahf: SF and ZF (bits 15 and 14 of RAX) into N and Z, CF (bit 8) into C as it is, V left alone; PF and AF as popfq sets them.
	const uint8_t source = host_register[rax];
	a.rmif(source, 12, 0b1100);
	a.rmif(source, 7, 0b0010);
	carry_inverted = false;
	if (flags_wanted(PF | AF)) {
		a.ubfx(s0, source, 10, 1);
		a.eor_imm(parity_register, s0, 1);
		a.ubfx(s0, source, 12, 1);
		a.eor(adjust_register, parity_register, s0, Shift::lsl, 4);
	}
}

void BlockTranslator::string(const Instruction &instruction)
{
	// stos and movs, one element or RCX of them with rep, forward or backward as DF says. RDI, RSI and RCX move after each element,
	// so a fault part way leaves them where x86 does. The elements are plain accesses, which x86 allows a fast string operation
	// (its stores may complete out of order); a barrier before orders them after earlier stores and, for movs, one after orders
	// later loads after theirs. No flag changes: the loop tests with cbz and cbnz.
	const unsigned size = instruction.operand_size;
	const bool movs = instruction.mnemonic == Mnemonic::movs;
	const bool rep = instruction.rep;
	const uint8_t rdi_host = host_register[rdi], rsi_host = host_register[rsi], rcx_host = host_register[rcx];
	const bool order = options.ordering != MemoryOrdering::hardware;
	const Assembler::Label done = a.label(), backward = a.label();
	if (order) {
		a.dmb(a64::Barrier::ishst);
		++stats.barriers;
	}
	if (rep)
		a.cbz(rcx_host, done);
	a.ldr(s3, state_register, state_offset::direction, 4);
	a.cbnz(s3, backward, false);
	for (const bool down : {false, true}) {
		if (down)
			a.bind(backward);
		const Assembler::Label loop = a.label();
		a.bind(loop);
		uint8_t value = host_register[rax];
		if (movs) {
			a.ldr(s1, rsi_host, 0, size);
			value = s1;
		}
		a.str(value, rdi_host, 0, size);
		down ? a.sub_imm(rdi_host, rdi_host, size) : a.add_imm(rdi_host, rdi_host, size);
		if (movs)
			down ? a.sub_imm(rsi_host, rsi_host, size) : a.add_imm(rsi_host, rsi_host, size);
		if (rep) {
			a.sub_imm(rcx_host, rcx_host, 1);
			a.cbnz(rcx_host, loop);
		}
		if (!down)
			a.b(done);
	}
	a.bind(done);
	if (order && movs) {
		a.dmb(a64::Barrier::ishld);
		++stats.barriers;
	}
}

void BlockTranslator::exchange(const Instruction &instruction)
{
	const Operand &first = instruction.operands[0];
	const Operand &second = instruction.operands[1];
	const unsigned size = first.size;
	if (instruction.mnemonic == Mnemonic::xchg) {
		if (first.kind == OperandKind::mem || second.kind == OperandKind::mem) {
			// xchg with memory is atomic whether or not it says lock.
			const Operand &memory = first.kind == OperandKind::mem ? first : second;
			const Operand &reg = first.kind == OperandKind::mem ? second : first;
			const uint8_t value = read(reg, s0, false);
			const Address at = address(memory, true);
			const Assembler::Label split = a.label(), join = a.label();
			if (size > 1)
				branch_if_split(at.base, size, split);
			a.swpal(value, s1, at.base, size);
			if (size > 1) {
				a.b(join);
				split_exit(split);
				a.bind(join);
			}
			write(reg, s1);
			return;
		}
		read(first, s0, false);
		read(second, s1, false);
		write(first, s1);
		write(second, s0);
		return;
	}
	const Address at = address(first, true);
	if (at.base != address_register)
		a.mov(address_register, at.base);
	const bool is64 = size == 8;
	if (instruction.mnemonic == Mnemonic::cmpxchg) {
		// casal compares with s0 and leaves the old value there; the flags are those of cmp accumulator, old value.
		const Operand accumulator{OperandKind::reg, static_cast<uint8_t>(size), rax};
		const uint8_t expected = read(accumulator, s0, false);
		const uint8_t replacement = read(second, s1, false);
		a.mov(s3, expected);
		const Assembler::Label split = a.label(), join = a.label();
		if (size > 1)
			branch_if_split(address_register, size, split);
		a.casal(s0, replacement, address_register, size);
		if (size > 1) {
			a.b(join);
			split_exit(split);
			a.bind(join);
		}
		const uint8_t top = static_cast<uint8_t>(size >= 4 ? 0 : 32 - size * 8);
		if (top) {
			a.lsl_imm(s4, s3, top, false);
			a.lsl_imm(s2, s0, top, false);
			a.sub(a64::zr, s4, s2, Shift::lsl, 0, false, true);
		} else
			a.sub(a64::zr, s3, s0, Shift::lsl, 0, is64, true);
		carry_inverted = true;
		if (flags_wanted(PF))
			a.sub(parity_register, s3, s0);
		if (flags_wanted(AF))
			a.eor(adjust_register, s3, s0);
		// The accumulator takes the old value only when the compare failed. A 32-bit exchange that succeeds leaves all of RAX as it
		// was, as x86 silicon does (Rosetta clears the upper half), so pick the whole register on equal before the flags change.
		if (size == 4) {
			const Operand whole{OperandKind::reg, 8, rax};
			const uint8_t before = read(whole, s2, false);
			a.mov(s4, s0, false);
			a.csel(s4, before, s4, Cond::eq);
			write(whole, s4);
		} else
			write(accumulator, s0);
		return;
	}
	// xadd: memory gets the sum, the register the old value; flags as for add.
	const uint8_t addend = read(second, s1, false);
	const Assembler::Label split = a.label(), join = a.label();
	if (size > 1)
		branch_if_split(address_register, size, split);
	a.ldaddal(addend, s0, address_register, size);
	if (size > 1) {
		a.b(join);
		split_exit(split);
		a.bind(join);
	}
	const uint8_t top = static_cast<uint8_t>(size >= 4 ? 0 : 32 - size * 8);
	if (flags_wanted(all_flags)) {
		if (top) {
			a.lsl_imm(s3, s0, top, false);
			a.lsl_imm(s4, addend, top, false);
			a.add(s2, s3, s4, Shift::lsl, 0, false, true);
			a.lsr_imm(s2, s2, top, false);
		} else
			a.add(s2, s0, addend, Shift::lsl, 0, is64, true);
		carry_inverted = false;
		if (flags_wanted(PF))
			a.mov(parity_register, s2);
		if (flags_wanted(AF))
			a.eor(adjust_register, s0, addend);
	}
	write(second, s0);
}

void BlockTranslator::exchange_double(const Instruction &instruction)
{
	// cmpxchg8b, with lock or without: one CASAL of EDX:EAX in s0, which takes the old value, with ECX:EBX in s1.
	const uint8_t rax_host = host_register[rax], rdx_host = host_register[rdx];
	const Address at = address(instruction.operands[0], true);
	if (at.base != address_register)
		a.mov(address_register, at.base);
	a.mov(s0, rax_host, false);
	a.orr(s0, s0, rdx_host, Shift::lsl, 32);
	a.mov(s1, host_register[rbx], false);
	a.orr(s1, s1, host_register[rcx], Shift::lsl, 32);
	a.mov(s3, s0);
	const Assembler::Label split = a.label(), join = a.label();
	branch_if_split(address_register, 8, split);
	a.casal(s0, s1, address_register, 8);
	a.b(join);
	split_exit(split);
	a.bind(join);
	// ZF alone changes, as in exchange_pair.
	a.eor(s3, s3, s0);
	a.emit(0xdac01000u | uint32_t(s3) << 5 | s3); // clz
	a.rmif(s3, 4, 0b0100);
	// Not equal: EAX and EDX take the old value, zero-extended. Equal: all of RAX and RDX stays, as on an EPYC.
	a.mov(s1, s0, false);
	a.csel(rax_host, rax_host, s1, Cond::eq);
	a.lsr_imm(s1, s0, 32);
	a.csel(rdx_host, rdx_host, s1, Cond::eq);
}

void BlockTranslator::exchange_pair(const Instruction &instruction)
{
	// cmpxchg16b, with lock or without: one CASPAL (acquire and release, as cmpxchg's casal). Its operands are pairs of an even register
	// and the next, and the scratch registers hold two: s1 and s2, which take RDX:RAX and then the old value, and x16 and s5 for
	// RCX:RBX, so an address in x16 moves to s3. RAX and RDX change only after the CASPAL, which may fault.
	static_assert(s1 % 2 == 0 && s2 == s1 + 1 && address_register % 2 == 0 && s5 == address_register + 1);
	const uint8_t rax_host = host_register[rax], rdx_host = host_register[rdx];
	uint8_t base = address(instruction.operands[0], true).base;
	check_alignment(instruction.operands[0], {base, 0});
	if (base == address_register) {
		a.mov(s3, address_register);
		base = s3;
	}
	a.mov(s1, rax_host);
	a.mov(s2, rdx_host);
	a.mov(address_register, host_register[rbx]);
	a.mov(s5, host_register[rcx]);
	a.caspal(s1, address_register, base);
	// ZF alone changes: clz of the difference has bit 6 set only when there is none.
	a.eor(s0, s1, rax_host);
	a.eor(s3, s2, rdx_host);
	a.orr(s0, s0, s3);
	a.emit(0xdac01000u | uint32_t(s0) << 5 | s0); // clz
	a.rmif(s0, 4, 0b0100);
	// The old value, which is what they held when it was equal.
	a.mov(rax_host, s1);
	a.mov(rdx_host, s2);
}

// RSP moves once the store is done: one that faults, on the guard page below a stack say, runs again. An access with writeback leaves
// its base alone when it faults.
void BlockTranslator::push_value(uint8_t value)
{
	const bool order = ordered({OperandKind::mem, 8, no_register, rsp});
	if (order && options.ordering == MemoryOrdering::rcpc) {
		a.sub_imm(address_register, host_register[rsp], 8);
		ordered_access(value, address_register, 8, true);
		a.mov(host_register[rsp], address_register);
		return;
	}
	if (order)
		a.dmb(a64::Barrier::ishst);
	a.str_pre(value, host_register[rsp], -8);
	++(order ? stats.barriers : stats.plain_accesses);
}

void BlockTranslator::load_stack(uint8_t target, uint8_t base)
{
	const bool order = ordered({OperandKind::mem, 8, no_register, rsp});
	if (order && options.ordering == MemoryOrdering::rcpc) {
		ordered_access(target, base, 8, false);
		return;
	}
	a.ldr(target, base, 0, 8);
	if (order)
		a.dmb(a64::Barrier::ishld);
	++(order ? stats.barriers : stats.plain_accesses);
}

void BlockTranslator::pop_value(uint8_t target)
{
	if (!ordered({OperandKind::mem, 8, no_register, rsp})) {
		a.ldr_post(target, host_register[rsp], 8);
		++stats.plain_accesses;
		return;
	}
	load_stack(target, host_register[rsp]);
	a.add_imm(host_register[rsp], host_register[rsp], 8);
}

void BlockTranslator::load_vector(uint8_t target, const Operand &memory, unsigned size)
{
	// LDAPR has no SIMD&FP form: an ordered load is a plain one followed by DMB ISHLD, a store DMB ISHST and a plain one, as with
	// MemoryOrdering::barriers. A misaligned address needs no other path.
	const bool order = ordered(memory);
	Address at = address(memory, false);
	if (!fits_offset(at.offset, size)) {
		a.mov_imm(s5, static_cast<uint64_t>(at.offset));
		a.add(address_register, at.base, s5);
		at = {address_register, 0};
	}
	check_alignment(memory, at);
	a.ldr_v(target, at.base, at.offset, size);
	if (order) {
		a.dmb(a64::Barrier::ishld);
		++stats.barriers;
	} else
		++stats.plain_accesses;
}

void BlockTranslator::store_vector(uint8_t source, const Operand &memory, unsigned size)
{
	const bool order = ordered(memory);
	Address at = address(memory, false);
	if (!fits_offset(at.offset, size)) {
		a.mov_imm(s5, static_cast<uint64_t>(at.offset));
		a.add(address_register, at.base, s5);
		at = {address_register, 0};
	}
	check_alignment(memory, at);
	if (order) {
		a.dmb(a64::Barrier::ishst);
		++stats.barriers;
	} else
		++stats.plain_accesses;
	a.str_v(source, at.base, at.offset, size);
}

uint8_t BlockTranslator::vector_source(const Operand &operand, uint8_t scratch)
{
	if (operand.kind == OperandKind::xmm)
		return operand.reg;
	load_vector(scratch, operand, operand.size);
	return scratch;
}

void BlockTranslator::sse_move(const Instruction &instruction)
{
	const Operand &target = instruction.operands[0], &source = instruction.operands[1];
	const auto kind = [](const Operand &operand) { return operand.kind; };
	switch (instruction.mnemonic) {
	case Mnemonic::movss: case Mnemonic::movsd: {
		const unsigned size = instruction.mnemonic == Mnemonic::movss ? 4 : 8;
		// Between registers only the low element moves; from memory the rest of the register clears, as ldr s and ldr d do.
		if (kind(target) == OperandKind::xmm && kind(source) == OperandKind::xmm)
			a.ins(target.reg, 0, source.reg, 0, size);
		else if (kind(target) == OperandKind::xmm)
			load_vector(target.reg, source, size);
		else
			store_vector(source.reg, target, size);
		return;
	}
	case Mnemonic::movd: case Mnemonic::movq: {
		const bool quad = instruction.mnemonic == Mnemonic::movq;
		if (kind(target) == OperandKind::xmm && kind(source) == OperandKind::xmm)
			a.simd(simd::fmov_d_d, target.reg, source.reg);
		else if (kind(target) == OperandKind::xmm && kind(source) == OperandKind::reg)
			a.simd(quad ? simd::fmov_d_x : simd::fmov_s_w, target.reg, host_register[source.reg]);
		else if (kind(target) == OperandKind::reg)
			a.simd(quad ? simd::fmov_x_d : simd::fmov_w_s, host_register[target.reg], source.reg);
		else if (kind(target) == OperandKind::xmm)
			load_vector(target.reg, source, quad ? 8 : 4);
		else
			store_vector(source.reg, target, quad ? 8 : 4);
		return;
	}
	case Mnemonic::movlps: case Mnemonic::movlpd: case Mnemonic::movhps: case Mnemonic::movhpd: {
		const unsigned half = instruction.mnemonic == Mnemonic::movhps || instruction.mnemonic == Mnemonic::movhpd ? 1 : 0;
		if (kind(target) == OperandKind::xmm) {
			load_vector(vs0, source, 8);
			a.ins(target.reg, half, vs0, 0, 8);
		} else if (half) {
			a.ins(vs0, 0, source.reg, 1, 8);
			store_vector(vs0, target, 8);
		} else
			store_vector(source.reg, target, 8);
		return;
	}
	case Mnemonic::movhlps: a.ins(target.reg, 0, source.reg, 1, 8); return;
	case Mnemonic::movlhps: a.ins(target.reg, 1, source.reg, 0, 8); return;
	default:
		// The whole register: movaps, movups, movapd, movupd, movdqa, movdqu and the non-temporal stores.
		if (kind(target) == OperandKind::xmm && kind(source) == OperandKind::xmm) {
			if (target.reg != source.reg)
				a.simd(simd::orr_16b, target.reg, source.reg, source.reg);
		} else if (kind(target) == OperandKind::xmm)
			load_vector(target.reg, source, 16);
		else
			store_vector(source.reg, target, 16);
		return;
	}
}

void BlockTranslator::sse_mask(const Instruction &instruction)
{
	// The sign bit of each element, gathered into the low byte of each doubleword with shifts and accumulates, then both bytes.
	const uint8_t source = instruction.operands[1].reg;
	switch (instruction.mnemonic) {
	case Mnemonic::movmskps:
		a.shift_imm(simd::ushr, vs0, source, 32, 31);
		a.shift_imm(simd::usra, vs0, vs0, 64, 31);
		a.umov(s0, vs0, 0, 1);
		a.umov(s1, vs0, 8, 1);
		a.orr(s0, s0, s1, Shift::lsl, 2, false);
		break;
	case Mnemonic::movmskpd:
		a.shift_imm(simd::ushr, vs0, source, 64, 63);
		a.umov(s0, vs0, 0, 1);
		a.umov(s1, vs0, 8, 1);
		a.orr(s0, s0, s1, Shift::lsl, 1, false);
		break;
	default:
		a.shift_imm(simd::ushr, vs0, source, 8, 7);
		a.shift_imm(simd::usra, vs0, vs0, 16, 7);
		a.shift_imm(simd::usra, vs0, vs0, 32, 14);
		a.shift_imm(simd::usra, vs0, vs0, 64, 28);
		a.umov(s0, vs0, 0, 1);
		a.umov(s1, vs0, 8, 1);
		a.orr(s0, s0, s1, Shift::lsl, 8, false);
		break;
	}
	write(instruction.operands[0], s0);
}

void BlockTranslator::sse_logic(const Instruction &instruction)
{
	const uint8_t target = instruction.operands[0].reg;
	const Operand &source_operand = instruction.operands[1];
	const Mnemonic mnemonic = instruction.mnemonic;
	const bool exclusive = mnemonic == Mnemonic::xorps || mnemonic == Mnemonic::xorpd || mnemonic == Mnemonic::pxor;
	if (exclusive && source_operand.kind == OperandKind::xmm && source_operand.reg == target) {
		a.simd(simd::movi_zero_2d, target, 0);
		return;
	}
	const uint8_t source = vector_source(source_operand, vs0);
	switch (mnemonic) {
	case Mnemonic::andps: case Mnemonic::andpd: case Mnemonic::pand: a.simd(simd::and_16b, target, target, source); break;
	// andn: the source and not the destination.
	case Mnemonic::andnps: case Mnemonic::andnpd: case Mnemonic::pandn: a.simd(simd::bic_16b, target, source, target); break;
	case Mnemonic::orps: case Mnemonic::orpd: case Mnemonic::por: a.simd(simd::orr_16b, target, target, source); break;
	default: a.simd(simd::eor_16b, target, target, source); break;
	}
}

void BlockTranslator::sse_arithmetic(const Instruction &instruction)
{
	// With FPCR.AH, Arm's NaN propagation (the first operand's NaN, quieted), default NaN (negative) and min and max (the second
	// operand when either is a NaN or both are zeros) are x86's, so each operation is one instruction: the destination is the first
	// operand, the source the second.
	struct Operation {
		Mnemonic ps, pd, ss, sd;
		uint32_t vector, scalar;
	};
	static constexpr Operation operations[] = {
		{Mnemonic::addps, Mnemonic::addpd, Mnemonic::addss, Mnemonic::addsd, simd::fadd_4s, simd::fadd_s},
		{Mnemonic::subps, Mnemonic::subpd, Mnemonic::subss, Mnemonic::subsd, simd::fsub_4s, simd::fsub_s},
		{Mnemonic::mulps, Mnemonic::mulpd, Mnemonic::mulss, Mnemonic::mulsd, simd::fmul_4s, simd::fmul_s},
		{Mnemonic::divps, Mnemonic::divpd, Mnemonic::divss, Mnemonic::divsd, simd::fdiv_4s, simd::fdiv_s},
		{Mnemonic::minps, Mnemonic::minpd, Mnemonic::minss, Mnemonic::minsd, simd::fmin_4s, simd::fmin_s},
		{Mnemonic::maxps, Mnemonic::maxpd, Mnemonic::maxss, Mnemonic::maxsd, simd::fmax_4s, simd::fmax_s},
		{Mnemonic::sqrtps, Mnemonic::sqrtpd, Mnemonic::sqrtss, Mnemonic::sqrtsd, simd::fsqrt_4s, simd::fsqrt_s},
	};
	const Mnemonic mnemonic = instruction.mnemonic;
	const uint8_t target = instruction.operands[0].reg;
	for (const Operation &operation : operations) {
		const bool packed = mnemonic == operation.ps || mnemonic == operation.pd;
		const bool scalar = mnemonic == operation.ss || mnemonic == operation.sd;
		if (!packed && !scalar)
			continue;
		const bool doubles = mnemonic == operation.pd || mnemonic == operation.sd;
		const bool unary = operation.vector == simd::fsqrt_4s;
		const uint8_t source = vector_source(instruction.operands[1], vs0);
		if (packed) {
			a.simd(operation.vector | (doubles ? simd::sz : 0), target, unary ? source : target, unary ? 0 : source);
			return;
		}
		// A scalar result clears the rest of an Arm register; x86 keeps the destination's upper elements.
		a.simd(operation.scalar | (doubles ? simd::sz : 0), vs1, unary ? source : target, unary ? 0 : source);
		a.ins(target, 0, vs1, 0, doubles ? 8 : 4);
		return;
	}
	throw std::logic_error("not an SSE arithmetic instruction");
}

void BlockTranslator::sse_compare(const Instruction &instruction)
{
	// cmpps, cmppd, cmpss and cmpsd: all ones where the predicate holds. Predicates 0-3 are eq, lt, le and unord, 4-7 their
	// negations; 8 more inverts the result for unordered operands (eq_uq, nge, ngt, false, neq_oq, ge, gt, true) and 16 more swaps
	// which predicates signal on a quiet NaN. fcmgt and fcmge signal on one, fcmeq only on a signaling NaN.
	const Mnemonic mnemonic = instruction.mnemonic;
	const bool doubles = mnemonic == Mnemonic::cmppd || mnemonic == Mnemonic::cmpsd;
	const bool scalar = mnemonic == Mnemonic::cmpss || mnemonic == Mnemonic::cmpsd;
	const uint32_t sz = doubles ? simd::sz : 0;
	const uint32_t eq = (scalar ? simd::fcmeq_s : simd::fcmeq_4s) | sz, ge = (scalar ? simd::fcmge_s : simd::fcmge_4s) | sz,
		gt = (scalar ? simd::fcmgt_s : simd::fcmgt_4s) | sz;
	const uint8_t target = instruction.operands[0].reg;
	const uint8_t source = vector_source(instruction.operands[1], vs0);
	const unsigned predicate = static_cast<unsigned>(instruction.operands[2].value) & compare_predicates;
	const unsigned relation = predicate & 3;
	const bool ordering = relation == 1 || relation == 2;
	const bool signals = ordering != ((predicate & 16) != 0);
	// eq_os, unord_s and the others that signal: an fcmge whose result is not used raises invalid on a quiet NaN.
	if (signals && !ordering)
		a.simd(ge, vs2, source, target);
	switch (relation) {
	case 0: a.simd(eq, vs1, target, source); break;
	case 1: case 2:
		if (signals) {
			a.simd(relation == 1 ? gt : ge, vs1, source, target);
			break;
		}
		// lt_oq and the other quiet ones: compare with NaNs replaced by zero (fcmeq signals on a signaling NaN alone), then clear the
		// unordered elements.
		a.simd(eq, vs2, target, target);
		a.simd(eq, vs3, source, source);
		a.simd(simd::and_16b, vs1, target, vs2);
		a.simd(simd::and_16b, vs2, vs2, vs3);
		a.simd(simd::and_16b, vs3, source, vs3);
		a.simd(relation == 1 ? gt : ge, vs1, vs3, vs1);
		a.simd(simd::and_16b, vs1, vs1, vs2);
		break;
	default:
		// ord: both are numbers; unord: not.
		a.simd(eq, vs1, target, target);
		a.simd(eq, vs2, source, source);
		a.simd(simd::and_16b, vs1, vs1, vs2);
		if ((predicate & 7) == 3)
			a.simd(simd::not_16b, vs1, vs1);
		break;
	}
	// Predicates 4 to 6 are the negations of 0 to 2.
	if ((predicate & 7) >= 4 && (predicate & 7) <= 6)
		a.simd(simd::not_16b, vs1, vs1);
	if (predicate & 8) {
		// The result for unordered elements inverted: r xor unordered, as not (r xor ordered).
		a.simd(eq, vs2, target, target);
		a.simd(eq, vs3, source, source);
		a.simd(simd::and_16b, vs2, vs2, vs3);
		a.simd(simd::eor_16b, vs1, vs1, vs2);
		a.simd(simd::not_16b, vs1, vs1);
	}
	if (scalar)
		a.ins(target, 0, vs1, 0, doubles ? 8 : 4);
	else
		a.simd(simd::orr_16b, target, vs1, vs1);
}

void BlockTranslator::sse_reciprocal(const Instruction &instruction)
{
	// rcpps, rsqrtps, rcpss and rsqrtss: x86 approximates within 1.5 * 2^-12 and raises nothing; this divides exactly (well within
	// that) and puts FPSR back. As x86: a denormal input counts as zero (an infinity of its sign), and a reciprocal below the smallest
	// normal becomes a zero of its sign. vh3 is free here, in SSE code and under avx().
	const Mnemonic mnemonic = instruction.mnemonic;
	const bool square_root = mnemonic == Mnemonic::rsqrtps || mnemonic == Mnemonic::rsqrtss;
	const bool scalar = mnemonic == Mnemonic::rcpss || mnemonic == Mnemonic::rsqrtss;
	const uint8_t target = instruction.operands[0].reg;
	const uint8_t source = vector_source(instruction.operands[1], vs0);
	a.mrs_fpsr(s3);
	// vs3: the sign bits; vs1: an infinity of each input's sign; vh3: 1.0; vs2: the result.
	a.simd(simd::movi_zero_2d, vs3, 0);
	a.simd(simd::fneg_4s, vs3, vs3);
	a.simd(simd::and_16b, vs1, source, vs3);
	a.mov_imm(s0, 0x3f8000003f800000);
	a.simd(simd::fmov_d_x, vh3, s0);
	a.dup(vh3, vh3, 8);
	a.simd(simd::fdiv_4s, vs1, vh3, vs1);
	if (square_root) {
		a.simd(simd::fsqrt_4s, vs2, source);
		a.simd(simd::fdiv_4s, vs2, vh3, vs2);
	} else
		a.simd(simd::fdiv_4s, vs2, vh3, source);
	// Inputs whose magnitude is below 0x00800000 (the smallest normal): the infinity.
	a.simd(simd::bic_16b, vh3, source, vs3);
	a.shift_imm(simd::ushr, vs3, vs3, 32, 8);
	a.simd(simd::cmgt_16b | simd::size_s, vh3, vs3, vh3);
	a.simd(simd::bsl_16b, vh3, vs1, vs2);
	if (!square_root) {
		// Results below the smallest normal (NaNs are above it): their sign alone.
		a.shift_imm(simd::shl, vs2, vs3, 32, 8);
		a.simd(simd::bic_16b, vs1, vh3, vs2);
		a.simd(simd::cmgt_16b | simd::size_s, vs1, vs3, vs1);
		a.simd(simd::bic_16b, vs1, vs1, vs2);
		a.simd(simd::bic_16b, vh3, vh3, vs1);
	}
	a.msr_fpsr(s3);
	if (scalar)
		a.ins(target, 0, vh3, 0, 4);
	else
		a.simd(simd::orr_16b, target, vh3, vh3);
}

void BlockTranslator::bmi(const Instruction &instruction)
{
	// BMI1, BMI2 and LZCNT, at 32 bits (W forms, the result zero-extended) and 64. Flags as the SDM defines them: N and Z from the
	// result with C and V clear (ands), then CF where the instruction sets it, ZF clear for blsmsk; PF and AF, undefined, are left.
	// mulx, pdep, pext, rorx and the shifts leave every flag alone (pdep and pext loop with cbz, which reads none).
	const Operand *operands = instruction.operands.data();
	const Mnemonic mnemonic = instruction.mnemonic;
	const bool is64 = instruction.operand_size == 8;
	const unsigned bits = is64 ? 64 : 32;
	const uint32_t sf = is64 ? 0x80000000u : 0;
	auto bic = [&](uint8_t rd, uint8_t rn, uint8_t rm) { a.emit(0x0a200000u | sf | uint32_t(rm) << 16 | uint32_t(rn) << 5 | rd); };
	auto clz = [&](uint8_t rd, uint8_t rn) { a.emit(0x5ac01000u | sf | uint32_t(rn) << 5 | rd); };
	auto rbit = [&](uint8_t rd, uint8_t rn) { a.emit(0x5ac00000u | sf | uint32_t(rn) << 5 | rd); };
	auto compare = [&](uint8_t rn, uint32_t value) { a.sub_imm(a64::zr, rn, value, false, is64, true); };
	// NZCV from the result; carry, when not zr, a 0 or 1 register for CF; clear_zero for blsmsk.
	auto flags = [&](uint8_t result, uint8_t carry, bool clear_zero) {
		if (!flags_wanted(all_flags))
			return;
		a.and_(a64::zr, result, result, is64, true);
		carry_inverted = false;
		if (carry == a64::zr && !clear_zero)
			return;
		a.mrs_nzcv(s5);
		if (clear_zero)
			a.bfi(s5, a64::zr, 30, 1, false);
		if (carry != a64::zr)
			a.orr(s5, s5, carry, Shift::lsl, 29, false);
		a.msr_nzcv(s5);
	};
	switch (mnemonic) {
	case Mnemonic::andn: {
		const uint8_t first = read(operands[1], s0), second = read(operands[2], s1);
		bic(s2, second, first);
		flags(s2, a64::zr, false);
		write(operands[0], s2);
		return;
	}
	case Mnemonic::bextr: {
		// The bits from start (control bits 7:0) for length (15:8); a start or length of the width or more gives 0 or every bit.
		const uint8_t value = read(operands[1], s0), control = read(operands[2], s1);
		a.ubfx(s2, control, 0, 8, false);
		a.ubfx(s3, control, 8, 8, false);
		a.lsrv(s4, value, s2, is64);
		compare(s2, bits);
		a.csel(s4, a64::zr, s4, Cond::cs, is64);
		a.mov_imm(s2, ~uint64_t(0), is64);
		a.lslv(s2, s2, s3, is64);
		compare(s3, bits);
		a.csel(s2, a64::zr, s2, Cond::cs, is64);
		bic(s4, s4, s2);
		flags(s4, a64::zr, false);
		write(operands[0], s4);
		return;
	}
	case Mnemonic::blsi: case Mnemonic::blsmsk: case Mnemonic::blsr: case Mnemonic::tzcnt: case Mnemonic::lzcnt: {
		const uint8_t value = read(operands[1], s0);
		// CF: the source is not zero (blsi) or is zero (the others).
		if (flags_wanted(all_flags)) {
			compare(value, 0);
			a.cset(s3, mnemonic == Mnemonic::blsi ? Cond::ne : Cond::eq);
		}
		switch (mnemonic) {
		case Mnemonic::blsi: a.sub(s2, a64::zr, value, Shift::lsl, 0, is64); a.and_(s2, value, s2, is64); break;
		case Mnemonic::blsmsk: a.sub_imm(s2, value, 1, false, is64); a.eor(s2, value, s2, Shift::lsl, 0, is64); break;
		case Mnemonic::blsr: a.sub_imm(s2, value, 1, false, is64); a.and_(s2, value, s2, is64); break;
		case Mnemonic::tzcnt: rbit(s2, value); clz(s2, s2); break;
		default: clz(s2, value); break;
		}
		flags(s2, s3, mnemonic == Mnemonic::blsmsk);
		write(operands[0], s2);
		return;
	}
	case Mnemonic::bzhi: {
		// The bits below index (bits 7:0 of the second source); an index of the width or more keeps them all and sets CF.
		const uint8_t value = read(operands[1], s0), index = read(operands[2], s1);
		a.ubfx(s2, index, 0, 8, false);
		a.mov_imm(s3, ~uint64_t(0), is64);
		a.lslv(s3, s3, s2, is64);
		compare(s2, bits);
		a.cset(s4, Cond::cs);
		a.csel(s3, a64::zr, s3, Cond::cs, is64);
		bic(s2, value, s3);
		flags(s2, s4, false);
		write(operands[0], s2);
		return;
	}
	case Mnemonic::mulx: {
		// RDX times the source, unsigned: the low half to the second operand, then the high half to the first (x86 writes the high
		// half last when both are one register).
		Operand rdx_operand = operands[2];
		rdx_operand.kind = OperandKind::reg;
		rdx_operand.reg = rdx;
		const uint8_t value = read(operands[2], s0), multiplier = read(rdx_operand, s1);
		if (is64) {
			a.mul(s2, multiplier, value);
			a.umulh(s3, multiplier, value);
		} else {
			// umull: the 64-bit product of two W registers.
			a.emit(0x9ba07c00u | uint32_t(value) << 16 | uint32_t(multiplier) << 5 | s2);
			a.lsr_imm(s3, s2, 32);
		}
		write(operands[1], s2);
		write(operands[0], s3);
		return;
	}
	case Mnemonic::pdep: case Mnemonic::pext: {
		// One pass per set bit of the mask (operands[2]), lowest first: pdep puts the source's next bit there, pext takes the bit
		// there to the result's next place. s1 the mask left, s2 the source (shifted, pdep) or the place (pext), s0 the result.
		const uint8_t source = read(operands[1], s2, false), mask = read(operands[2], s1, false);
		if (source != s2)
			a.mov(s2, source, is64);
		if (mask != s1)
			a.mov(s1, mask, is64);
		a.mov_imm(s0, 0);
		if (mnemonic == Mnemonic::pext)
			a.mov(s4, s2);
		const Assembler::Label loop = a.label(), done = a.label();
		if (mnemonic == Mnemonic::pext)
			a.mov_imm(s2, 0);
		a.bind(loop);
		a.cbz(s1, done, is64);
		// s3: the mask's lowest set bit.
		a.sub(s3, a64::zr, s1, Shift::lsl, 0, is64);
		a.and_(s3, s1, s3, is64);
		if (mnemonic == Mnemonic::pdep) {
			// The source's low bit as all ones or zero, kept at that bit.
			a.sbfx(s5, s2, 0, 1, is64);
			a.and_(s5, s5, s3, is64);
			a.orr(s0, s0, s5, Shift::lsl, 0, is64);
			a.lsr_imm(s2, s2, 1, is64);
		} else {
			// The source's bit at that place, moved to the result's next place s2.
			rbit(s5, s3);
			clz(s5, s5);
			a.lsrv(s5, s4, s5, is64);
			a.ubfx(s5, s5, 0, 1, is64);
			a.lslv(s5, s5, s2, is64);
			a.orr(s0, s0, s5, Shift::lsl, 0, is64);
			a.add_imm(s2, s2, 1, false, is64);
		}
		a.sub_imm(s5, s1, 1, false, is64);
		a.and_(s1, s1, s5, is64);
		a.b(loop);
		a.bind(done);
		write(operands[0], s0);
		return;
	}
	case Mnemonic::rorx: {
		const uint8_t value = read(operands[1], s0);
		const unsigned amount = static_cast<unsigned>(operands[2].value) & (bits - 1);
		// extr of the value with itself.
		a.emit((is64 ? 0x93c00000u : 0x13800000u) | uint32_t(value) << 16 | amount << 10 | uint32_t(value) << 5 | s2);
		write(operands[0], s2);
		return;
	}
	default: {
		// sarx, shlx and shrx: the count is taken modulo the width, as lslv, lsrv and asrv take it.
		const uint8_t value = read(operands[1], s0), count = read(operands[2], s1);
		if (mnemonic == Mnemonic::shlx)
			a.lslv(s2, value, count, is64);
		else if (mnemonic == Mnemonic::shrx)
			a.lsrv(s2, value, count, is64);
		else
			a.asrv(s2, value, count, is64);
		write(operands[0], s2);
		return;
	}
	}
}

void BlockTranslator::sse_ordered_compare(const Instruction &instruction)
{
	// comis and ucomis: ZF, PF and CF are 111 unordered, 000 greater, 001 less, 100 equal; OF, SF and AF are cleared. fcmp leaves
	// unordered as V, so ZF is EQ or VS and CF is LT (N != V, which unordered also satisfies). comis signals on a quiet NaN, as fcmpe.
	const Mnemonic mnemonic = instruction.mnemonic;
	const bool doubles = mnemonic == Mnemonic::comisd || mnemonic == Mnemonic::ucomisd;
	const bool signaling = mnemonic == Mnemonic::comiss || mnemonic == Mnemonic::comisd;
	const uint8_t target = instruction.operands[0].reg;
	const uint8_t source = vector_source(instruction.operands[1], vs0);
	a.simd(simd::fcmp_s | (doubles ? simd::sz : 0) | (signaling ? simd::signal_any : 0), 0, target, source);
	if (!flags_wanted(all_flags))
		return;
	a.cset(s0, Cond::vs);
	a.cset(s1, Cond::eq);
	a.orr(s1, s1, s0, Shift::lsl, 0, false);
	// C holds the inverse of CF, the form block boundaries keep.
	a.cset(s2, Cond::ge);
	a.lsl_imm(s1, s1, 30, false);
	a.orr(s1, s1, s2, Shift::lsl, 29, false);
	a.msr_nzcv(s1);
	carry_inverted = true;
	if (flags_wanted(PF | AF)) {
		// An even low byte (0) when unordered, an odd one otherwise; the same value for AF's source leaves AF clear.
		a.eor_imm(parity_register, s0, 1, false);
		a.mov(adjust_register, parity_register);
	}
}

void BlockTranslator::convert_to_integer(uint8_t source, bool doubles, bool truncate, unsigned size)
{
	// Out of range or NaN, x86 gives the integer indefinite (the lowest integer of the width) where fcvtzs saturates and gives 0 for
	// NaN. frintx rounds as FPCR says (MXCSR.RC) and reports inexact, so fcvtzs then converts an integer. The fix-up compares, so NZCV
	// is kept when a later instruction reads it.
	const uint32_t sz = doubles ? simd::sz : 0;
	uint8_t value = source;
	if (!truncate) {
		// frintx reports inexact for 2147483647.5, which then does not fit: x86 raises only invalid there. FPSR is cleared around
		// the pair and merged back below without inexact when invalid was raised.
		a.mrs_fpsr(s3);
		a.msr_fpsr(a64::zr);
		a.simd(simd::frintx_s | sz, vs1, source);
		value = vs1;
	}
	const bool keep = flags_wanted(all_flags);
	if (keep)
		a.mrs_nzcv(s4);
	const bool is64 = size == 8;
	a.simd(simd::fcvtzs_w_s | (is64 ? simd::sf : 0) | sz, s0, value);
	a.simd(simd::fcmp_s | sz, 0, value, value);
	a.mov_imm(s1, is64 ? 0x8000000000000000ull : 0x80000000ull, is64);
	a.csel(s0, s1, s0, Cond::vs, is64);
	if (doubles && !is64) {
		// 2147483647.5 truncates to the highest int32, which saturation also gives: compare with 2^31 instead.
		a.mov_imm(s2, 0x41e0000000000000ull);
		a.simd(simd::fmov_d_x, vs2, s2);
		a.simd(simd::fcmp_s | sz, 0, value, vs2);
		a.csel(s0, s1, s0, Cond::ge, false);
	} else {
		// No single (nor double, for int64) converts to the highest integer exactly: only saturation gives it. V: it plus one overflows.
		a.add_imm(a64::zr, s0, 1, false, is64, true);
		a.csel(s0, s1, s0, Cond::vs, is64);
	}
	if (!truncate) {
		a.mrs_fpsr(s1);
		a.and_imm(s2, s1, 1, false);
		a.lsl_imm(s2, s2, 4, false);
		a.orn(s2, a64::zr, s2, false);
		a.and_(s1, s1, s2, false);
		a.orr(s1, s1, s3, Shift::lsl, 0, false);
		a.msr_fpsr(s1);
	}
	if (keep)
		a.msr_nzcv(s4);
}

void BlockTranslator::sse_convert(const Instruction &instruction)
{
	const Mnemonic mnemonic = instruction.mnemonic;
	const Operand &target_operand = instruction.operands[0], &source_operand = instruction.operands[1];
	const uint8_t target = target_operand.reg;
	switch (mnemonic) {
	case Mnemonic::cvtsi2ss: case Mnemonic::cvtsi2sd: {
		const bool doubles = mnemonic == Mnemonic::cvtsi2sd;
		const uint8_t value = read(source_operand, s0);
		a.simd(simd::scvtf_s_w | (source_operand.size == 8 ? simd::sf : 0) | (doubles ? simd::sz : 0), vs1, value);
		a.ins(target, 0, vs1, 0, doubles ? 8 : 4);
		return;
	}
	case Mnemonic::cvtss2si: case Mnemonic::cvttss2si: case Mnemonic::cvtsd2si: case Mnemonic::cvttsd2si: {
		const bool doubles = mnemonic == Mnemonic::cvtsd2si || mnemonic == Mnemonic::cvttsd2si;
		const bool truncate = mnemonic == Mnemonic::cvttss2si || mnemonic == Mnemonic::cvttsd2si;
		convert_to_integer(vector_source(source_operand, vs0), doubles, truncate, target_operand.size);
		write(target_operand, s0);
		return;
	}
	case Mnemonic::cvtpd2dq: case Mnemonic::cvttpd2dq: {
		// Two doubles to two int32 in the low quadword, the rest cleared: element by element, for the indefinite and the flags.
		const bool truncate = mnemonic == Mnemonic::cvttpd2dq;
		const uint8_t source = vector_source(source_operand, vs0);
		a.ins(vs3, 0, source, 1, 8);
		convert_to_integer(source, true, truncate, 4);
		a.mov(s6, s0, false);
		convert_to_integer(vs3, true, truncate, 4);
		a.orr(s0, s6, s0, Shift::lsl, 32);
		a.simd(simd::fmov_d_x, target, s0);
		return;
	}
	case Mnemonic::cvtps2dq: case Mnemonic::cvttps2dq: {
		// fcvtzs saturates; where the value is not below 2^31 (a NaN is not either) x86 gives 0x80000000, as fcvtzs already does below
		// -2^31.
		uint8_t value = vector_source(source_operand, vs0);
		if (mnemonic == Mnemonic::cvtps2dq) {
			a.simd(simd::frintx_4s, vs1, value);
			value = vs1;
		}
		a.simd(simd::fcvtzs_4s, vs2, value);
		a.mov_imm(s0, 0x4f000000, false);
		a.simd(simd::dup_4s_w, vs3, s0);
		a.simd(simd::fcmgt_4s, vs3, vs3, value);
		a.simd(simd::and_16b, vs2, vs2, vs3);
		a.simd(simd::not_16b, vs3, vs3);
		a.shift_imm(simd::shl, vs3, vs3, 32, 31);
		a.simd(simd::orr_16b, target, vs2, vs3);
		return;
	}
	default: break;
	}
	const uint8_t source = vector_source(source_operand, vs0);
	switch (mnemonic) {
	case Mnemonic::cvtss2sd: a.simd(simd::fcvt_d_s, vs1, source); a.ins(target, 0, vs1, 0, 8); return;
	case Mnemonic::cvtsd2ss: a.simd(simd::fcvt_s_d, vs1, source); a.ins(target, 0, vs1, 0, 4); return;
	case Mnemonic::cvtps2pd: a.simd(simd::fcvtl_2d, target, source); return;
	// The two singles go to the low quadword and the rest clears, as a 64-bit vector write does.
	case Mnemonic::cvtpd2ps: a.simd(simd::fcvtn_2s, target, source); return;
	case Mnemonic::cvtdq2ps: a.simd(simd::scvtf_4s, target, source); return;
	case Mnemonic::cvtdq2pd:
		a.simd(simd::sxtl_2d, vs1, source);
		a.simd(simd::scvtf_4s | simd::sz, target, vs1);
		return;
	default: throw std::logic_error("not an SSE conversion");
	}
}

void BlockTranslator::sse_integer(const Instruction &instruction)
{
	struct Operation {
		Mnemonic mnemonic;
		uint32_t opcode;
	};
	using enum Mnemonic;
	static constexpr Operation elementwise[] = {
		{paddb, simd::add_16b}, {paddw, simd::add_16b | simd::size_h}, {paddd, simd::add_16b | simd::size_s},
		{paddq, simd::add_16b | simd::size_d}, {psubb, simd::sub_16b}, {psubw, simd::sub_16b | simd::size_h},
		{psubd, simd::sub_16b | simd::size_s}, {psubq, simd::sub_16b | simd::size_d}, {paddsb, simd::sqadd_16b},
		{paddsw, simd::sqadd_16b | simd::size_h}, {paddusb, simd::uqadd_16b}, {paddusw, simd::uqadd_16b | simd::size_h},
		{psubsb, simd::sqsub_16b}, {psubsw, simd::sqsub_16b | simd::size_h}, {psubusb, simd::uqsub_16b},
		{psubusw, simd::uqsub_16b | simd::size_h}, {pmullw, simd::mul_16b | simd::size_h}, {pcmpeqb, simd::cmeq_16b},
		{pcmpeqw, simd::cmeq_16b | simd::size_h}, {pcmpeqd, simd::cmeq_16b | simd::size_s}, {pcmpgtb, simd::cmgt_16b},
		{pcmpgtw, simd::cmgt_16b | simd::size_h}, {pcmpgtd, simd::cmgt_16b | simd::size_s}, {pavgb, simd::urhadd_16b},
		{pavgw, simd::urhadd_16b | simd::size_h}, {pminub, simd::umin_16b}, {pmaxub, simd::umax_16b},
		{pminsw, simd::smin_16b | simd::size_h}, {pmaxsw, simd::smax_16b | simd::size_h},
	};
	const uint8_t target = instruction.operands[0].reg;
	const uint8_t source = vector_source(instruction.operands[1], vs0);
	for (const Operation &operation : elementwise)
		if (operation.mnemonic == instruction.mnemonic) {
			a.simd(operation.opcode, target, target, source);
			return;
		}
	switch (instruction.mnemonic) {
	case pmulhw: case pmulhuw: {
		// The high halves of the 32-bit products.
		const uint32_t multiply = (instruction.mnemonic == pmulhw ? simd::smull_8h : simd::umull_8h) | simd::size_h;
		a.simd(multiply, vs1, target, source);
		a.simd(multiply | simd::q, vs2, target, source);
		a.simd(simd::uzp2_16b | simd::size_h, target, vs1, vs2);
		return;
	}
	case pmuludq:
		// The low doublewords of both quadwords, multiplied to quadwords.
		a.simd(simd::xtn_8b | simd::size_s, vs1, target);
		a.simd(simd::xtn_8b | simd::size_s, vs2, source);
		a.simd(simd::umull_8h | simd::size_s, target, vs1, vs2);
		return;
	case pmaddwd:
		a.simd(simd::smull_8h | simd::size_h, vs1, target, source);
		a.simd(simd::smull_8h | simd::size_h | simd::q, vs2, target, source);
		a.simd(simd::addp_16b | simd::size_s, target, vs1, vs2);
		return;
	case psadbw:
		// The sum of the absolute differences of each eight bytes, in the low word of their quadword.
		a.simd(simd::uabd_16b, vs1, target, source);
		a.simd(simd::uaddlp_16b, vs1, vs1);
		a.simd(simd::uaddlp_16b | simd::size_h, vs1, vs1);
		a.simd(simd::uaddlp_16b | simd::size_s, target, vs1);
		return;
	default: throw std::logic_error("not an SSE integer instruction");
	}
}

void BlockTranslator::sse_shift(const Instruction &instruction)
{
	using enum Mnemonic;
	const Mnemonic mnemonic = instruction.mnemonic;
	const uint8_t target = instruction.operands[0].reg;
	const Operand &count_operand = instruction.operands[1];
	if (mnemonic == psrldq || mnemonic == pslldq) {
		// Whole bytes, zeros shifted in: ext with a zero register.
		const unsigned count = static_cast<unsigned>(count_operand.value) & 0xff;
		if (count == 0)
			return;
		a.simd(simd::movi_zero_2d, count > 15 ? target : vs1, 0);
		if (count > 15)
			return;
		if (mnemonic == psrldq)
			a.ext(target, target, vs1, count);
		else
			a.ext(target, vs1, target, 16 - count);
		return;
	}
	const bool left = mnemonic == psllw || mnemonic == pslld || mnemonic == psllq;
	const bool arithmetic = mnemonic == psraw || mnemonic == psrad;
	const unsigned bits = mnemonic == psllw || mnemonic == psrlw || mnemonic == psraw ? 16 :
		mnemonic == pslld || mnemonic == psrld || mnemonic == psrad ? 32 : 64;
	const uint32_t size = bits == 16 ? simd::size_h : bits == 32 ? simd::size_s : simd::size_d;
	if (count_operand.kind == OperandKind::imm) {
		// A count beyond the width clears the elements, or fills them with their sign.
		unsigned count = static_cast<unsigned>(count_operand.value) & 0xff;
		if (count >= bits) {
			if (!arithmetic) {
				a.simd(simd::movi_zero_2d, target, 0);
				return;
			}
			count = bits - 1;
		}
		if (count)
			a.shift_imm(left ? simd::shl : arithmetic ? simd::sshr : simd::ushr, target, target, bits, count);
		return;
	}
	// By the unsigned low quadword of an XMM register or of memory: ushl and sshl take a signed byte per element, and clear or fill
	// for any count from the width on, so the count is limited to the width.
	const uint8_t source = vector_source(count_operand, vs0);
	a.simd(simd::fmov_x_d, s0, source);
	const bool keep = flags_wanted(all_flags);
	if (keep)
		a.mrs_nzcv(s4);
	a.mov_imm(s1, bits);
	a.sub(a64::zr, s0, s1, Shift::lsl, 0, true, true);
	a.csel(s0, s1, s0, Cond::hi);
	if (keep)
		a.msr_nzcv(s4);
	if (!left)
		a.sub(s0, a64::zr, s0);
	a.simd(simd::dup_w | (bits / 8) << 16, vs1, s0);
	a.simd((arithmetic ? simd::sshl_16b : simd::ushl_16b) | size, target, target, vs1);
}

void BlockTranslator::sse3(const Instruction &instruction)
{
	const Mnemonic mnemonic = instruction.mnemonic;
	const uint8_t target = instruction.operands[0].reg;
	const Operand &source_operand = instruction.operands[1];
	const bool doubles = mnemonic == Mnemonic::addsubpd || mnemonic == Mnemonic::haddpd || mnemonic == Mnemonic::hsubpd;
	const uint32_t sz = doubles ? simd::sz : 0;
	const uint32_t elements = doubles ? simd::size_d : simd::size_s;
	switch (mnemonic) {
	case Mnemonic::movddup:
		if (source_operand.kind == OperandKind::mem) {
			load_vector(vs0, source_operand, 8);
			a.dup(target, vs0, 8);
		} else
			a.dup(target, source_operand.reg, 8);
		return;
	// From memory; the upper half of vlddqu ymm comes here as a register (avx()).
	case Mnemonic::lddqu:
		if (source_operand.kind == OperandKind::xmm)
			a.simd(simd::orr_16b, target, source_operand.reg, source_operand.reg);
		else
			load_vector(target, source_operand, 16);
		return;
	default: break;
	}
	const uint8_t source = vector_source(source_operand, vs0);
	switch (mnemonic) {
	case Mnemonic::movsldup: a.simd(simd::trn1_16b | simd::size_s, target, source, source); return;
	case Mnemonic::movshdup: a.simd(simd::trn2_16b | simd::size_s, target, source, source); return;
	// The pairs of each operand in turn: faddp adds the first element of a pair to the second, as x86 does.
	case Mnemonic::haddps: case Mnemonic::haddpd: a.simd(simd::faddp_4s | sz, target, target, source); return;
	case Mnemonic::hsubps: case Mnemonic::hsubpd:
		a.simd(simd::uzp1_16b | elements, vs1, target, source);
		a.simd(simd::uzp2_16b | elements, vs2, target, source);
		a.simd(simd::fsub_4s | sz, target, vs1, vs2);
		return;
	default:
		// addsub: the even elements subtract, the odd ones add. The source's even elements are negated first (exact; fneg leaves a
		// NaN's sign alone under FPCR.AH), then one fadd.
		a.simd(simd::fneg_4s | sz, vs1, source);
		if (doubles) {
			a.ins(vs1, 1, source, 1, 8);
		} else {
			a.simd(simd::movi_low_singles, vs2, 0);
			a.simd(simd::bsl_16b, vs2, vs1, source);
			a.simd(simd::orr_16b, vs1, vs2, vs2);
		}
		a.simd(simd::fadd_4s | sz, target, target, vs1);
		return;
	}
}

void BlockTranslator::ssse3(const Instruction &instruction)
{
	using enum Mnemonic;
	const Mnemonic mnemonic = instruction.mnemonic;
	const uint8_t target = instruction.operands[0].reg;
	const uint8_t source = vector_source(instruction.operands[1], vs0);
	const uint32_t size = mnemonic == phaddw || mnemonic == phaddsw || mnemonic == phsubw || mnemonic == phsubsw || mnemonic == psignw ||
			mnemonic == pabsw ? simd::size_h : mnemonic == phaddd || mnemonic == phsubd || mnemonic == psignd || mnemonic == pabsd ?
		simd::size_s : 0;
	switch (mnemonic) {
	case pshufb:
		// A byte with bit 7 set selects 0; tbl gives 0 for any index from 16 on, so bits 6-4 are cleared and bit 7 kept.
		a.simd(simd::movi_8f, vs2, 0);
		a.simd(simd::and_16b, vs1, source, vs2);
		a.simd(simd::tbl_16b, target, target, vs1);
		return;
	case phaddw: case phaddd: a.simd(simd::addp_16b | size, target, target, source); return;
	case phaddsw: case phsubw: case phsubd: case phsubsw:
		a.simd(simd::uzp1_16b | size, vs1, target, source);
		a.simd(simd::uzp2_16b | size, vs2, target, source);
		a.simd((mnemonic == phaddsw ? simd::sqadd_16b : mnemonic == phsubsw ? simd::sqsub_16b : simd::sub_16b) | size, target, vs1, vs2);
		return;
	case pmaddubsw:
		// Unsigned bytes of the destination times signed bytes of the source fit a halfword exactly; adjacent pairs add with signed
		// saturation.
		a.simd(simd::uxtl_8h, vs1, target, 0);
		a.simd(simd::uxtl_8h | simd::q, vs2, target, 0);
		a.simd(simd::sxtl_8h, vs3, source, 0);
		a.simd(simd::mul_16b | simd::size_h, vs1, vs1, vs3);
		a.simd(simd::sxtl_8h | simd::q, vs3, source, 0);
		a.simd(simd::mul_16b | simd::size_h, vs2, vs2, vs3);
		a.simd(simd::uzp1_16b | simd::size_h, vs3, vs1, vs2);
		a.simd(simd::uzp2_16b | simd::size_h, vs1, vs1, vs2);
		a.simd(simd::sqadd_16b | simd::size_h, target, vs3, vs1);
		return;
	case pmulhrsw:
		// ((a * b >> 14) + 1) >> 1 is (a * b + 2^14) >> 15, truncated to 16 bits: -32768 * -32768 gives 0x8000, where sqrdmulh would
		// saturate.
		a.simd(simd::smull_4s, vs1, target, source);
		a.simd(simd::smull_4s | simd::q, vs2, target, source);
		a.simd(simd::rshrn_4h_15, target, vs1, 0);
		a.simd(simd::rshrn_4h_15 | simd::q, target, vs2, 0);
		return;
	case psignb: case psignw: case psignd:
		a.simd(simd::neg_16b | size, vs1, target);
		a.simd(simd::cmlt_zero_16b | size, vs2, source);
		a.simd(simd::bsl_16b, vs2, vs1, target);
		a.simd(simd::cmeq_zero_16b | size, vs3, source);
		a.simd(simd::bic_16b, target, vs2, vs3);
		return;
	case pabsb: case pabsw: case pabsd: a.simd(simd::abs_16b | size, target, source); return;
	default: {
		// palignr: bytes imm8 on of the destination above the source, zeros beyond.
		const auto shift = static_cast<unsigned>(instruction.operands[2].value & 0xff);
		if (shift < 16)
			a.ext(target, source, target, shift);
		else if (shift < 32) {
			a.simd(simd::movi_zero_2d, vs1, 0);
			a.ext(target, target, vs1, shift - 16);
		} else
			a.simd(simd::movi_zero_2d, target, 0);
		return;
	}
	}
}

namespace {

// imm5 of ins (general) and dup (element): element index of size bytes.
uint32_t element_imm5(unsigned index, unsigned size)
{
	const unsigned log = size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3;
	return uint32_t(((index << (log + 1)) | (1u << log)) & 31) << 16;
}

}

void BlockTranslator::sse41(const Instruction &instruction)
{
	using enum Mnemonic;
	const Mnemonic mnemonic = instruction.mnemonic;
	const Operand *operands = instruction.operands.data();
	const auto imm = [&](unsigned at) { return static_cast<unsigned>(operands[at].value & 0xff); };
	switch (mnemonic) {
	case pextrb: case pextrw: case pextrd: case pextrq: case extractps: {
		// An element of the XMM register into a general register (zero-extended) or memory of its size.
		const unsigned size = mnemonic == pextrb ? 1 : mnemonic == pextrw ? 2 : mnemonic == pextrq ? 8 : 4;
		a.umov(s0, operands[1].reg, imm(2) % (16 / size), size);
		if (operands[0].kind == OperandKind::mem)
			store_memory(s0, operands[0], size);
		else
			write(operands[0], s0);
		return;
	}
	case pinsrb: case pinsrw: case pinsrd: case pinsrq: {
		const unsigned size = mnemonic == pinsrb ? 1 : mnemonic == pinsrw ? 2 : mnemonic == pinsrq ? 8 : 4;
		const uint8_t value = operands[1].kind == OperandKind::mem ? (load_memory(s0, operands[1], size), s0) : read(operands[1], s0);
		a.simd(simd::ins_general | element_imm5(imm(2) % (16 / size), size), operands[0].reg, value);
		return;
	}
	default: break;
	}
	const uint8_t target = operands[0].reg;
	const Operand &source_operand = operands[1];
	switch (mnemonic) {
	case pmovsxbw: case pmovsxbd: case pmovsxbq: case pmovsxwd: case pmovsxwq: case pmovsxdq: case pmovzxbw: case pmovzxbd:
	case pmovzxbq: case pmovzxwd: case pmovzxwq: case pmovzxdq: {
		// Widen step by step: bytes to halfwords, halfwords to words, words to doublewords.
		const bool sign = mnemonic <= pmovsxdq;
		const unsigned from = mnemonic == pmovsxbw || mnemonic == pmovsxbd || mnemonic == pmovsxbq || mnemonic == pmovzxbw ||
				mnemonic == pmovzxbd || mnemonic == pmovzxbq ? 1 : mnemonic == pmovsxdq || mnemonic == pmovzxdq ? 4 : 2;
		const unsigned to = mnemonic == pmovsxbw || mnemonic == pmovzxbw ? 2 : mnemonic == pmovsxbd || mnemonic == pmovzxbd ||
				mnemonic == pmovsxwd || mnemonic == pmovzxwd ? 4 : 8;
		uint8_t value = source_operand.reg;
		if (source_operand.kind == OperandKind::mem) {
			load_vector(vs0, source_operand, source_operand.size);
			value = vs0;
		}
		for (unsigned size = from; size < to; size *= 2) {
			const uint32_t opcode = size == 1 ? (sign ? simd::sxtl_8h : simd::uxtl_8h) : size == 2 ? (sign ? simd::sxtl_4s : simd::uxtl_4s) :
				(sign ? simd::sxtl_2d : simd::uxtl_2d);
			a.simd(opcode, size * 2 == to ? target : vs1, value, 0);
			value = vs1;
		}
		return;
	}
	case movntdqa:
		if (source_operand.kind == OperandKind::xmm)
			a.simd(simd::orr_16b, target, source_operand.reg, source_operand.reg);
		else
			load_vector(target, source_operand, 16);
		return;
	case insertps: {
		// The source element (imm8 bits 7:6, or the 4 bytes of memory) into element bits 5:4, then the elements of bits 3:0 cleared.
		if (source_operand.kind == OperandKind::mem) {
			load_vector(vs0, source_operand, 4);
			a.ins(target, (imm(2) >> 4) & 3, vs0, 0, 4);
		} else
			a.ins(target, (imm(2) >> 4) & 3, source_operand.reg, imm(2) >> 6, 4);
		a.simd(simd::movi_zero_2d, vs1, 0);
		for (unsigned i = 0; i < 4; ++i)
			if (imm(2) >> i & 1)
				a.ins(target, i, vs1, 0, 4);
		return;
	}
	case roundss: case roundsd: case roundps: case roundpd: {
		const bool scalar = mnemonic == roundss || mnemonic == roundsd;
		const bool doubles = mnemonic == roundsd || mnemonic == roundpd;
		const uint8_t source = source_operand.kind == OperandKind::mem ? (load_vector(vs0, source_operand, source_operand.size), vs0) :
			source_operand.reg;
		const unsigned control = imm(2);
		const uint32_t sz = doubles ? simd::sz : 0;
		const uint8_t result = scalar ? vs1 : target;
		// Bit 2: MXCSR's mode (frinti, or frintx when bit 3 lets PE be raised). Otherwise bits 1:0 name it: without bit 3 PE must be
		// raised too, which only frintx does, so FPCR's RMode is set to that mode around it.
		if (control & 4)
			a.simd((scalar ? (control & 8 ? simd::frinti_s : simd::frintx_s) : (control & 8 ? simd::frinti_4s : simd::frintx_4s)) | sz,
				result, source);
		else if (control & 8) {
			static constexpr uint32_t vector[] = {simd::frintn_4s, simd::frintm_4s, simd::frintp_4s, simd::frintz_4s};
			static constexpr uint32_t one[] = {simd::frintn_s, simd::frintm_s, simd::frintp_s, simd::frintz_s};
			a.simd((scalar ? one[control & 3] : vector[control & 3]) | sz, result, source);
		} else {
			// x86's 0 nearest, 1 down, 2 up, 3 zero are RMode 0, 2, 1, 3.
			static constexpr uint8_t rmode[] = {0, 2, 1, 3};
			a.mrs_fpcr(s1);
			a.mov(s2, s1);
			a.mov_imm(s3, rmode[control & 3], false);
			a.bfi(s2, s3, 22, 2);
			a.msr_fpcr(s2);
			a.simd((scalar ? simd::frintx_s : simd::frintx_4s) | sz, result, source);
			a.msr_fpcr(s1);
		}
		if (scalar)
			a.ins(target, 0, vs1, 0, doubles ? 8 : 4);
		return;
	}
	default: break;
	}
	const uint8_t source = vector_source(source_operand, vs0);
	switch (mnemonic) {
	case pblendvb: case blendvps: case blendvpd: {
		const uint32_t size = mnemonic == blendvps ? simd::size_s : mnemonic == blendvpd ? simd::size_d : 0;
		a.simd(simd::cmlt_zero_16b | size, vs1, operands[2].reg);
		a.simd(simd::bsl_16b, vs1, source, target);
		a.simd(simd::orr_16b, target, vs1, vs1);
		return;
	}
	case ptest: {
		// ZF: the destination and the source share no bit; CF: the source has no bit the destination lacks. AF, OF, PF and SF clear.
		a.simd(simd::and_16b, vs1, target, source);
		a.simd(simd::bic_16b, vs2, source, target);
		test_flags();
		return;
	}
	case pmuldq:
		a.simd(simd::uzp1_16b | simd::size_s, vs1, target, target);
		a.simd(simd::uzp1_16b | simd::size_s, vs2, source, source);
		a.simd(simd::smull_2d, target, vs1, vs2);
		return;
	case pcmpeqq: a.simd(simd::cmeq_16b | simd::size_d, target, target, source); return;
	case packusdw:
		a.simd(simd::sqxtun_4h, vs1, target, 0);
		a.simd(simd::sqxtun_4h | simd::q, vs1, source, 0);
		a.simd(simd::orr_16b, target, vs1, vs1);
		return;
	case pminsb: a.simd(simd::smin_16b, target, target, source); return;
	case pminsd: a.simd(simd::smin_16b | simd::size_s, target, target, source); return;
	case pminuw: a.simd(simd::umin_16b | simd::size_h, target, target, source); return;
	case pminud: a.simd(simd::umin_16b | simd::size_s, target, target, source); return;
	case pmaxsb: a.simd(simd::smax_16b, target, target, source); return;
	case pmaxsd: a.simd(simd::smax_16b | simd::size_s, target, target, source); return;
	case pmaxuw: a.simd(simd::umax_16b | simd::size_h, target, target, source); return;
	case pmaxud: a.simd(simd::umax_16b | simd::size_s, target, target, source); return;
	case pmulld: a.simd(simd::mul_16b | simd::size_s, target, target, source); return;
	case phminposuw: {
		// The lowest halfword and the index of its first occurrence; the rest cleared.
		a.simd(simd::uminv_h, vs1, source);
		a.simd(simd::dup_element | element_imm5(0, 2), vs2, vs1);
		a.simd(simd::cmeq_16b | simd::size_h, vs2, source, vs2);
		a.mov_imm(s0, 0x0003000200010000ull);
		a.mov_imm(s1, 0x0007000600050004ull);
		a.simd(simd::fmov_d_x, vs3, s0);
		a.simd(simd::ins_general | element_imm5(1, 8), vs3, s1);
		a.simd(simd::orn_16b, vs3, vs3, vs2);
		a.simd(simd::uminv_h, vs3, vs3);
		a.umov(s0, vs1, 0, 2);
		a.umov(s1, vs3, 0, 2);
		a.orr(s0, s0, s1, Shift::lsl, 16, false);
		a.simd(simd::fmov_s_w, target, s0);
		return;
	}
	case blendps: case blendpd: case pblendw: {
		const unsigned size = mnemonic == blendps ? 4 : mnemonic == blendpd ? 8 : 2;
		for (unsigned i = 0; i < 16 / size; ++i)
			if (imm(2) >> i & 1)
				a.ins(target, i, source, i, size);
		return;
	}
	case dpps: case dppd: {
		// Products of the elements imm8 bits 7:4 (5:4) select, +0.0 elsewhere so they raise nothing, summed as x86 does: (p0 + p1) +
		// (p2 + p3); the sum goes to the elements bits 3:0 (1:0) select, +0.0 to the others.
		const bool doubles = mnemonic == dppd;
		const unsigned count = doubles ? 2 : 4, size = doubles ? 8 : 4;
		const uint32_t sz = doubles ? simd::sz : 0;
		auto mask = [&](unsigned bits, uint8_t into) {
			uint64_t words[2] = {};
			for (unsigned i = 0; i < count; ++i)
				if (bits >> i & 1)
					words[i * size / 8] |= (size == 8 ? ~0ull : 0xffffffffull) << (i * size % 8 * 8);
			a.mov_imm(s0, words[0]);
			a.mov_imm(s1, words[1]);
			a.simd(simd::fmov_d_x, into, s0);
			a.simd(simd::ins_general | element_imm5(1, 8), into, s1);
		};
		mask(imm(2) >> 4, vs3);
		a.simd(simd::and_16b, vs1, target, vs3);
		a.simd(simd::and_16b, vs2, source, vs3);
		a.simd(simd::fmul_4s | sz, vs1, vs1, vs2);
		a.simd(simd::faddp_4s | sz, vs1, vs1, vs1);
		if (!doubles)
			a.simd(simd::faddp_4s, vs1, vs1, vs1);
		mask(imm(2) & 15, vs3);
		a.simd(simd::and_16b, target, vs1, vs3);
		return;
	}
	default: {
		// mpsadbw: eight sums of four absolute byte differences, a block of the destination (imm8 bit 2: bytes 0 or 4 on) sliding
		// against four bytes of the source (bits 1:0: from byte 0, 4, 8 or 12).
		const unsigned from = (imm(2) >> 2 & 1) * 4, block = (imm(2) & 3) * 4;
		for (unsigned j = 0; j < 4; ++j) {
			a.ext(vs1, target, target, from + j);
			a.simd(simd::dup_element | element_imm5(block + j, 1), vs2, source);
			a.simd((j == 0 ? simd::uabdl_8h : simd::uabal_8h), vs3, vs1, vs2);
		}
		a.simd(simd::orr_16b, target, vs3, vs3);
		return;
	}
	}
}

void BlockTranslator::sse_shuffle(const Instruction &instruction)
{
	using enum Mnemonic;
	const Mnemonic mnemonic = instruction.mnemonic;
	const uint8_t target = instruction.operands[0].reg;
	const uint8_t source = vector_source(instruction.operands[1], vs0);
	struct Interleave {
		Mnemonic mnemonic;
		uint32_t opcode;
	};
	static constexpr Interleave interleaves[] = {
		{punpcklbw, simd::zip1_16b}, {punpcklwd, simd::zip1_16b | simd::size_h}, {punpckldq, simd::zip1_16b | simd::size_s},
		{punpcklqdq, simd::zip1_16b | simd::size_d}, {punpckhbw, simd::zip2_16b}, {punpckhwd, simd::zip2_16b | simd::size_h},
		{punpckhdq, simd::zip2_16b | simd::size_s}, {punpckhqdq, simd::zip2_16b | simd::size_d}, {unpcklps, simd::zip1_16b | simd::size_s},
		{unpcklpd, simd::zip1_16b | simd::size_d}, {unpckhps, simd::zip2_16b | simd::size_s}, {unpckhpd, simd::zip2_16b | simd::size_d},
	};
	for (const Interleave &interleave : interleaves)
		if (interleave.mnemonic == mnemonic) {
			a.simd(interleave.opcode, target, target, source);
			return;
		}
	const unsigned order = static_cast<unsigned>(instruction.count == 3 ? instruction.operands[2].value : 0) & 0xff;
	switch (mnemonic) {
	case packsswb: case packssdw: case packuswb: {
		// The destination's elements narrowed to the low half, the source's to the high half.
		const uint32_t narrow = (mnemonic == packuswb ? simd::sqxtun_8b : simd::sqxtn_8b) | (mnemonic == packssdw ? simd::size_h : 0);
		a.simd(narrow, vs1, target);
		a.simd(narrow | simd::q, vs1, source);
		break;
	}
	case pshufd:
		for (unsigned i = 0; i < 4; ++i)
			a.ins(vs1, i, source, order >> (2 * i) & 3, 4);
		break;
	case pshuflw: case pshufhw: {
		// Four words of one half chosen from that half, the other half as it is.
		const unsigned half = mnemonic == pshufhw ? 4 : 0;
		a.simd(simd::orr_16b, vs1, source, source);
		for (unsigned i = 0; i < 4; ++i)
			a.ins(vs1, half + i, source, half + (order >> (2 * i) & 3), 2);
		break;
	}
	case shufps:
		// Two singles from the destination, then two from the source.
		for (unsigned i = 0; i < 4; ++i)
			a.ins(vs1, i, i < 2 ? target : source, order >> (2 * i) & 3, 4);
		break;
	case shufpd:
		a.ins(vs1, 0, target, order & 1, 8);
		a.ins(vs1, 1, source, order >> 1 & 1, 8);
		break;
	default: throw std::logic_error("not an SSE shuffle");
	}
	a.simd(simd::orr_16b, target, vs1, vs1);
}

void BlockTranslator::exit_with(ExitReason reason, uint64_t rip)
{
	a.mov_imm(s4, rip);
	a.str(s4, state_register, state_offset::rip, 8);
	a.mov_imm(s0, static_cast<uint32_t>(reason), false);
	a.ldr(address_register, state_register, state_offset::exit_trampoline, 8);
	a.br(address_register);
}

void BlockTranslator::exit_to(uint64_t target)
{
	// A b the runtime can point at the target's translation; until then it reaches a stub that asks for one.
	PendingExit exit{a.label(), a.label(), target, a.size(), here()};
	a.bind(exit.site);
	a.b(exit.stub);
	pending.push_back(exit);
}

void BlockTranslator::exit_indirect()
{
	// The target is in x16. Look it up without touching NZCV, which may be live into the target.
	const Assembler::Label miss = a.label();
	a.ldr(s5, state_register, state_offset::lookup_table, 8);
	a.ubfx(s0, address_register, 0, lookup_bits);
	a.add(s5, s5, s0, Shift::lsl, 4);
	a.ldp(s1, s2, s5, 0);
	a.eor(s1, s1, address_register);
	a.cbnz(s1, miss);
	a.br(s2);
	a.bind(miss);
	a.str(address_register, state_register, state_offset::rip, 8);
	a.mov_imm(s0, static_cast<uint32_t>(ExitReason::lookup_miss), false);
	a.ldr(address_register, state_register, state_offset::exit_trampoline, 8);
	a.br(address_register);
}

void BlockTranslator::finish_exits()
{
	for (const CoreCall &call : core_calls) {
		a.bind(call.start);
		mark(call.origin);
		if (call.region)
			x87_region_call(call.operation, call.base, call.fault);
		else {
			if (call.base != a64::zr && call.base != address_register)
				a.mov(address_register, call.base);
			a.mov_imm(s0, call.operation);
			a.ldr(s5, state_register, state_offset::x87_gate, 8);
			a.blr(s5);
			a.cbnz(s0, call.fault, false);
		}
		// Neither the gate nor the core keeps constant_register.
		if (call.constant)
			a.mov_imm(constant_register, call.constant_value);
		a.b(call.back);
	}
	for (const RuntimeExit &exit : runtime_exits) {
		a.bind(exit.start);
		mark(exit.origin);
		if (exit.region)
			restore_after_core(a);
		if (exit.invert)
			a.cfinv();
		exit_with(exit.reason, exit.rip);
	}
	for (const Unaligned &path : unaligned) {
		a.bind(path.start);
		mark(path.origin);
		if (path.store) {
			a.dmb(a64::Barrier::ish);
			a.str(path.reg, path.base, 0, path.size);
		} else {
			a.ldr(path.reg, path.base, 0, path.size);
			a.dmb(a64::Barrier::ishld);
		}
		a.b(path.back);
	}
	for (const PendingExit &exit : pending) {
		a.bind(exit.stub);
		mark(exit.origin);
		a.mov_imm(s4, exit.target);
		a.str(s4, state_register, state_offset::rip, 8);
		// x10: the execute address of the b to patch, which only the code knows once placed.
		a.adr(s1, exit.site);
		a.mov_imm(s0, static_cast<uint32_t>(ExitReason::chain), false);
		a.ldr(address_register, state_register, state_offset::exit_trampoline, 8);
		a.br(address_register);
		block.exits.push_back({static_cast<uint32_t>(exit.word), exit.target});
	}
}

void BlockTranslator::clear_high(uint8_t ymm)
{
	a.simd(simd::movi_zero_2d, vh3, 0);
	store_high(vh3, ymm);
}

uint8_t BlockTranslator::high_source(const Operand &operand, uint8_t target)
{
	if (operand.kind == OperandKind::xmm) {
		load_high(target, operand.reg);
		return target;
	}
	Operand high = operand;
	high.value += 16;
	high.size = 16;
	load_vector(target, high, 16);
	return target;
}

void BlockTranslator::load_halves(const Operand &memory, uint8_t low, uint8_t high)
{
	Operand half = memory;
	half.size = 16;
	load_vector(low, half, 16);
	high_source(memory, high);
}

void BlockTranslator::avx(const Instruction &instruction)
{
	const Mnemonic mnemonic = instruction.mnemonic;
	const Operand *operands = instruction.operands.data();
	if (mnemonic == Mnemonic::vzeroupper || mnemonic == Mnemonic::vzeroall) {
		a.simd(simd::movi_zero_2d, vh3, 0);
		for (uint8_t r = 0; r < 16; ++r) {
			store_high(vh3, r);
			if (mnemonic == Mnemonic::vzeroall)
				a.simd(simd::movi_zero_2d, r, 0);
		}
		return;
	}
	if (mnemonic >= Mnemonic::vfmadd132ps)
		return avx_fma(instruction);
	switch (mnemonic) {
	case Mnemonic::ptest: case Mnemonic::vtestps: case Mnemonic::vtestpd: return avx_test(instruction);
	case Mnemonic::vpermilps: case Mnemonic::vpermilpd: return avx_permute(instruction);
	case Mnemonic::vmaskmovps: case Mnemonic::vmaskmovpd: case Mnemonic::vmaskmovdqu: case Mnemonic::vpmaskmovd:
	case Mnemonic::vpmaskmovq:
		return avx_masked(instruction);
	case Mnemonic::vpermq: case Mnemonic::vpermpd: case Mnemonic::vpermd: case Mnemonic::vpermps: return avx_cross(instruction);
	case Mnemonic::vpgatherdd: case Mnemonic::vpgatherdq: case Mnemonic::vpgatherqd: case Mnemonic::vpgatherqq:
	case Mnemonic::vgatherdps: case Mnemonic::vgatherdpd: case Mnemonic::vgatherqps: case Mnemonic::vgatherqpd:
		return avx_gather(instruction);
	case Mnemonic::vpsllvd: case Mnemonic::vpsllvq: case Mnemonic::vpsrlvd: case Mnemonic::vpsrlvq: case Mnemonic::vpsravd:
		return avx_variable_shift(instruction);
	case Mnemonic::vpblendd: {
		// The dwords chosen by imm8 bits, as blendps chooses singles.
		Instruction blend = instruction;
		blend.mnemonic = Mnemonic::blendps;
		return avx(blend);
	}
	default: break;
	}
	if (mnemonic >= avx_first)
		return avx_lanes(instruction);
	const bool wide = instruction.vector_size == 32;
	const bool extend = mnemonic == Mnemonic::pmovsxbw || mnemonic == Mnemonic::pmovsxbd || mnemonic == Mnemonic::pmovsxbq ||
		mnemonic == Mnemonic::pmovsxwd || mnemonic == Mnemonic::pmovsxwq || mnemonic == Mnemonic::pmovsxdq ||
		mnemonic == Mnemonic::pmovzxbw || mnemonic == Mnemonic::pmovzxbd || mnemonic == Mnemonic::pmovzxbq ||
		mnemonic == Mnemonic::pmovzxwd || mnemonic == Mnemonic::pmovzxwq || mnemonic == Mnemonic::pmovzxdq;
	if (wide && (mnemonic == Mnemonic::cvtps2pd || mnemonic == Mnemonic::cvtdq2pd || mnemonic == Mnemonic::cvtpd2ps ||
		mnemonic == Mnemonic::cvttpd2dq || mnemonic == Mnemonic::cvtpd2dq || extend))
		return avx_convert(instruction);
	// The SSE handlers below see the VEX predicates of vcmpps and the others.
	struct Predicates {
		unsigned &mask;
		~Predicates() { mask = 7; }
	} predicates{compare_predicates};
	compare_predicates = 31;
	if (wide && (mnemonic == Mnemonic::movmskps || mnemonic == Mnemonic::movmskpd || mnemonic == Mnemonic::pmovmskb))
		return avx_mask(instruction);
	const Operand &target = operands[0];
	const bool writes_vector = target.kind == OperandKind::xmm && mnemonic != Mnemonic::comiss && mnemonic != Mnemonic::comisd &&
		mnemonic != Mnemonic::ucomiss && mnemonic != Mnemonic::ucomisd;
	// The shifts by a count in an XMM register or memory use its low 128 bits in both halves.
	const bool count_shift = !vex_unary(instruction) && instruction.count == 3 && operands[2].kind != OperandKind::imm &&
		(mnemonic == Mnemonic::psllw || mnemonic == Mnemonic::pslld || mnemonic == Mnemonic::psllq || mnemonic == Mnemonic::psrlw ||
			mnemonic == Mnemonic::psrld || mnemonic == Mnemonic::psrlq || mnemonic == Mnemonic::psraw || mnemonic == Mnemonic::psrad);
	if (target.kind == OperandKind::mem) {
		// Stores: the low half as SSE stores it, then the upper half 16 bytes on. x86 writes no byte of a store that faults; two
		// stores of 16 bytes would leave the first written when the second faults. So each page is probed first with an atomic add
		// of zero (staddb wzr), which needs write access and changes nothing, even with another thread writing. The moves that check
		// that their operand is aligned need none: it lies on one page.
		if (wide && !alignment)
			// With its segment base (effective_address() leaves it out, as lea does).
			probe_vector_store(address(target, true).base, 32);
		translate(legacy_form(instruction, 0));
		if (wide) {
			load_high(vh0, operands[1].reg);
			Operand high = target;
			high.value += 16;
			high.size = 16;
			store_vector(vh0, high, 16);
		}
		return;
	}
	if (!writes_vector) {
		translate(legacy_form(instruction, target.reg));
		return;
	}
	const uint8_t destination = target.reg;
	// x86's exceptions are precise: an instruction whose memory operand faults changes no register. So every load comes before the
	// first write to the destination, and before the first operation, which may raise MXCSR's flags: the halves of a memory operand
	// into vlow and vh1, the low half's result into vh2, the upper half's into vh0, and only then the destination's two halves.
	const auto from_vector = [](Instruction &half, uint8_t reg) {
		half.operands[1] = Operand{};
		half.operands[1].kind = OperandKind::xmm;
		half.operands[1].size = 16;
		half.operands[1].reg = reg;
	};
	if (vex_unary(instruction)) {
		if (wide) {
			const bool loads = operands[1].kind == OperandKind::mem;
			if (loads && vector_move(mnemonic))
				load_halves(operands[1], vh2, vh0);
			else {
				Instruction low = legacy_form(instruction, vh2), high = legacy_form(instruction, vh0);
				if (loads) {
					load_halves(operands[1], vlow, vh1);
					from_vector(low, vlow);
				} else
					high_source(operands[1], vh1);
				from_vector(high, vh1);
				translate(low);
				translate(high);
			}
			store_high(vh0, destination);
			a.simd(simd::orr_16b, destination, vh2, vh2);
			return;
		}
		translate(legacy_form(instruction, destination));
		clear_high(destination);
		return;
	}
	const Operand &first = operands[1], &second = operands[2];
	const bool high_from_second = wide && !count_shift && second.kind != OperandKind::imm;
	Instruction low = legacy_form(instruction, 0);
	if (high_from_second && second.kind == OperandKind::mem) {
		load_halves(second, vlow, vh1);
		from_vector(low, vlow);
	} else if (high_from_second)
		high_source(second, vh1);
	// The low half: the destination starts as the first source, in vh2 when the instruction has an upper half or a memory operand
	// (so nothing is written before the loads) or when the destination is the second source (which must be read first).
	// vblendvps and the others read a third source, the selector, which may be the destination too.
	const bool blendv = mnemonic == Mnemonic::blendvps || mnemonic == Mnemonic::blendvpd || mnemonic == Mnemonic::pblendvb;
	const bool second_is_destination = first.reg != destination && ((second.kind == OperandKind::xmm && second.reg == destination) ||
		(blendv && operands[3].reg == destination));
	const uint8_t working = wide || second.kind == OperandKind::mem || second_is_destination ? vh2 : destination;
	if (first.reg != working)
		a.simd(simd::orr_16b, working, first.reg, first.reg);
	low.operands[0].reg = working;
	translate(low);
	if (wide) {
		load_high(vh0, first.reg);
		Instruction high = legacy_form(instruction, vh0);
		if (high_from_second)
			from_vector(high, vh1);
		// vshufpd takes bits 3:2 of its imm8 for the upper half (vshufps the same four fields for both).
		if (mnemonic == Mnemonic::shufpd)
			high.operands[2].value = (operands[3].value >> 2) & 3;
		// vblendvps and the others: the selector's upper half.
		if (blendv) {
			load_high(vh3, operands[3].reg);
			high.operands[2].reg = vh3;
		}
		// vblendps and vblendpd: one imm8 bit per element across both halves.
		if (mnemonic == Mnemonic::blendps)
			high.operands[2].value = (operands[3].value >> 4) & 15;
		if (mnemonic == Mnemonic::blendpd)
			high.operands[2].value = (operands[3].value >> 2) & 3;
		// vmpsadbw: the upper half's offsets in imm8 bits 5:3.
		if (mnemonic == Mnemonic::mpsadbw)
			high.operands[2].value = (operands[3].value >> 3) & 7;
		translate(high);
		store_high(vh0, destination);
	}
	if (working != destination)
		a.simd(simd::orr_16b, destination, working, working);
	if (!wide)
		clear_high(destination);
}

void BlockTranslator::test_flags()
{
	// ptest and the others: vs1 holds the destination and the source, vs2 the source and not the destination.
	a.umov(s0, vs1, 0, 8);
	a.umov(s1, vs1, 1, 8);
	a.orr(s0, s0, s1);
	a.umov(s1, vs2, 0, 8);
	a.umov(s2, vs2, 1, 8);
	a.orr(s1, s1, s2);
	if (flags_wanted(all_flags)) {
		// Z = (s0 == 0); C, the inverse of CF, = (s1 != 0); N = V = 0.
		a.sub_imm(s2, s0, 0, false, true, true);
		a.cset(s2, Cond::eq);
		a.sub_imm(s3, s1, 0, false, true, true);
		a.cset(s3, Cond::ne);
		a.lsl_imm(s2, s2, 30, false);
		a.orr(s2, s2, s3, Shift::lsl, 29, false);
		a.msr_nzcv(s2);
		carry_inverted = true;
		if (flags_wanted(PF | AF)) {
			// An odd low byte (PF clear), the same for AF's source (AF clear).
			a.mov_imm(parity_register, 1);
			a.mov(adjust_register, parity_register);
		}
	}
}

void BlockTranslator::avx_test(const Instruction &instruction)
{
	// vptest at either width: ZF and CF over all 256 bits. Every load comes first; nothing but the flags is written.
	const Operand &first = instruction.operands[0], &second = instruction.operands[1];
	uint8_t low = second.reg;
	if (second.kind == OperandKind::mem) {
		Operand half = second;
		half.size = 16;
		load_vector(vs0, half, 16);
		low = vs0;
	}
	if (instruction.vector_size == 32) {
		const uint8_t high = high_source(second, vh1);
		load_high(vh0, first.reg);
		a.simd(simd::and_16b, vh2, vh0, high);
		a.simd(simd::bic_16b, vh3, high, vh0);
	}
	a.simd(simd::and_16b, vs1, first.reg, low);
	a.simd(simd::bic_16b, vs2, low, first.reg);
	if (instruction.vector_size == 32) {
		a.simd(simd::orr_16b, vs1, vs1, vh2);
		a.simd(simd::orr_16b, vs2, vs2, vh3);
	}
	// vtestps and vtestpd look at the sign bits alone.
	if (instruction.mnemonic != Mnemonic::ptest) {
		const uint32_t size = instruction.mnemonic == Mnemonic::vtestps ? simd::size_s : simd::size_d;
		a.simd(simd::cmlt_zero_16b | size, vs1, vs1);
		a.simd(simd::cmlt_zero_16b | size, vs2, vs2);
	}
	test_flags();
}

void BlockTranslator::avx_permute(const Instruction &instruction)
{
	// vpermilps and vpermilpd: each element chosen from its own 128-bit half, by imm8 or by bits of a selector vector (bits 1:0 of
	// each single, bit 1 of each double); the data is the first source, the selector the second. Loads first: a memory operand's
	// low half into vs0, the upper halves into vh1 (data) and vh3 (selector).
	const Operand *operands = instruction.operands.data();
	const bool doubles = instruction.mnemonic == Mnemonic::vpermilpd;
	const bool wide = instruction.vector_size == 32;
	const bool by_imm = operands[2].kind == OperandKind::imm;
	const Operand &memory_source = by_imm ? operands[1] : operands[2];
	const uint8_t destination = operands[0].reg;
	uint8_t low_memory = memory_source.reg;
	if (memory_source.kind == OperandKind::mem) {
		Operand half = memory_source;
		half.size = 16;
		load_vector(vs0, half, 16);
		low_memory = vs0;
	}
	const uint8_t data_low = by_imm ? low_memory : operands[1].reg;
	uint8_t data_high = 0, selector_high = 0;
	if (wide) {
		data_high = by_imm ? high_source(operands[1], vh1) : (load_high(vh1, operands[1].reg), vh1);
		if (!by_imm)
			selector_high = high_source(operands[2], vh3);
	}
	if (by_imm) {
		const unsigned imm = static_cast<unsigned>(operands[2].value) & 0xff;
		for (unsigned half = 0; half < (wide ? 2u : 1u); ++half) {
			const uint8_t from = half ? data_high : data_low, into = half ? vh0 : vh2;
			if (doubles) {
				a.ins(into, 0, from, imm >> (2 * half) & 1, 8);
				a.ins(into, 1, from, imm >> (2 * half + 1) & 1, 8);
			} else
				for (unsigned i = 0; i < 4; ++i)
					a.ins(into, i, from, imm >> (2 * i) & 3, 4);
		}
	} else {
		// tbl with byte indices built from the selector: for singles (bit 1) * 8 + (bit 0) * 4 + the byte's place in the element, for
		// doubles (bit 1) * 8 + its place. vs1 and vs2 hold the constants.
		a.mov_imm(s0, doubles ? 0x0808080808080808 : 0x0404040404040404);
		a.simd(simd::fmov_d_x, vs1, s0);
		a.dup(vs1, vs1, 8);
		a.mov_imm(s0, doubles ? 0x0706050403020100 : 0x0302010003020100);
		a.simd(simd::fmov_d_x, vs2, s0);
		a.dup(vs2, vs2, 8);
		for (unsigned half = 0; half < (wide ? 2u : 1u); ++half) {
			const uint8_t selector = half ? selector_high : low_memory;
			const uint8_t from = half ? data_high : data_low, into = half ? vh0 : vh2;
			const unsigned bits = doubles ? 64 : 32;
			const uint32_t size = doubles ? simd::size_d : simd::size_s;
			// vs3: bit 1 as a mask of the element, its 8s kept (the 4s doubled); then for singles bit 0 with its 4s added. into is free
			// until tbl writes it, as from and the selector are other registers.
			a.shift_imm(simd::shl, vs3, selector, bits, bits - 2);
			a.simd(simd::cmlt_zero_16b | size, vs3, vs3);
			a.simd(simd::and_16b, vs3, vs3, vs1);
			if (!doubles) {
				a.simd(simd::add_16b, vs3, vs3, vs3);
				a.shift_imm(simd::shl, into, selector, bits, bits - 1);
				a.simd(simd::cmlt_zero_16b | size, into, into);
				a.simd(simd::and_16b, into, into, vs1);
				a.simd(simd::add_16b, vs3, vs3, into);
			}
			a.simd(simd::add_16b, vs3, vs3, vs2);
			a.simd(simd::tbl_16b, into, from, vs3);
		}
	}
	if (wide)
		store_high(vh0, destination);
	a.simd(simd::orr_16b, destination, vh2, vh2);
	if (!wide)
		clear_high(destination);
}

void BlockTranslator::avx_masked(const Instruction &instruction)
{
	// vmaskmovps, vmaskmovpd and vmaskmovdqu: an element moves where its selector's sign bit is set; no other element is read or
	// written, so it cannot fault. Each element is a branch around its access. A store probes every element that will be written first
	// (staddb wzr, as avx() does) so that a fault leaves memory as it was.
	const Operand *operands = instruction.operands.data();
	const Mnemonic mnemonic = instruction.mnemonic;
	const unsigned size = mnemonic == Mnemonic::vmaskmovps || mnemonic == Mnemonic::vpmaskmovd ? 4 :
		mnemonic == Mnemonic::vmaskmovpd || mnemonic == Mnemonic::vpmaskmovq ? 8 : 1;
	const bool wide = instruction.vector_size == 32;
	const unsigned count = instruction.vector_size / size;
	const unsigned per_half = 16 / size;
	Operand memory;
	const bool bytes = mnemonic == Mnemonic::vmaskmovdqu || mnemonic == Mnemonic::maskmovdqu;
	if (bytes) {
		memory.kind = OperandKind::mem;
		memory.base = 7;
		memory.index = no_register;
		memory.scale = 1;
	} else
		memory = operands[0].kind == OperandKind::mem ? operands[0] : operands[2];
	memory.size = static_cast<uint8_t>(size);
	const bool store = bytes || operands[0].kind == OperandKind::mem;
	const uint8_t selector = operands[1].reg;
	const uint8_t data = bytes ? operands[0].reg : store ? operands[2].reg : 0;
	if (wide) {
		load_high(vh1, selector);
		if (store)
			load_high(vh3, data);
	}
	auto element = [&](unsigned i) {
		Operand at = memory;
		at.value += static_cast<int64_t>(i * size);
		return at;
	};
	auto skip_unless_selected = [&](unsigned i, Assembler::Label skip) {
		a.umov(s2, i < per_half ? selector : vh1, i % per_half, size);
		a.tbz(s2, static_cast<uint8_t>(size * 8 - 1), skip);
	};
	if (store) {
		for (unsigned i = 0; i < count; ++i) {
			const Assembler::Label skip = a.label();
			skip_unless_selected(i, skip);
			constant_valid = false;
			probe_vector_store(address(element(i), true).base, size);
			a.bind(skip);
		}
		for (unsigned i = 0; i < count; ++i) {
			const Assembler::Label skip = a.label();
			skip_unless_selected(i, skip);
			a.umov(s0, i < per_half ? data : vh3, i % per_half, size);
			constant_valid = false;
			store_memory(s0, element(i), size);
			a.bind(skip);
		}
		constant_valid = false;
		return;
	}
	// A load: the elements into vh2 and vh0, zero where not selected, then the destination.
	a.simd(simd::movi_zero_2d, vh2, 0);
	a.simd(simd::movi_zero_2d, vh0, 0);
	for (unsigned i = 0; i < count; ++i) {
		const Assembler::Label skip = a.label();
		skip_unless_selected(i, skip);
		constant_valid = false;
		load_memory(s0, element(i), size);
		a.simd(simd::ins_general | element_imm5(i % per_half, size), i < per_half ? vh2 : vh0, s0);
		a.bind(skip);
	}
	constant_valid = false;
	const uint8_t destination = operands[0].reg;
	store_high(vh0, destination);
	a.simd(simd::orr_16b, destination, vh2, vh2);
}

void BlockTranslator::avx_convert(const Instruction &instruction)
{
	// The 256-bit conversions that change the width run the SSE one twice: cvtps2pd and cvtdq2pd on each 8-byte half of 16 bytes
	// into a YMM register, cvtpd2ps, cvtpd2dq and cvttpd2dq on each 16-byte half of 32 bytes into an XMM register (its upper half
	// cleared). The source goes into vh1 (and vh3) first.
	const Operand *operands = instruction.operands.data();
	const uint8_t destination = operands[0].reg;
	const Operand &source = operands[1];
	const bool widening = instruction.vector_size == 32 && operands[0].size == 32;
	// The bytes of the source each half converts: half of what the instruction reads (vpmovzxbd ymm reads 8, each half 4).
	unsigned source_size = 16;
	switch (instruction.mnemonic) {
	case Mnemonic::pmovsxbd: case Mnemonic::pmovzxbd: case Mnemonic::pmovsxwq: case Mnemonic::pmovzxwq: source_size = 8; break;
	case Mnemonic::pmovsxbq: case Mnemonic::pmovzxbq: source_size = 4; break;
	default: break;
	}
	Instruction half = legacy_form(instruction, vh2);
	half.operands[1] = Operand{};
	half.operands[1].kind = OperandKind::xmm;
	half.operands[1].size = 16;
	if (source.kind == OperandKind::mem) {
		Operand low = source;
		low.size = static_cast<uint8_t>(widening ? source_size : 16);
		load_vector(vh1, low, low.size);
	} else
		a.simd(simd::orr_16b, vh1, source.reg, source.reg);
	if (widening) {
		a.ext(vh3, vh1, vh1, source_size / 2);
		half.operands[1].reg = vh1;
		translate(half);
		half.operands[0].reg = vh0;
		half.operands[1].reg = vh3;
		translate(half);
		store_high(vh0, destination);
		a.simd(simd::orr_16b, destination, vh2, vh2);
		return;
	}
	high_source(source, vh3);
	half.operands[1].reg = vh1;
	translate(half);
	half.operands[0].reg = vh0;
	half.operands[1].reg = vh3;
	translate(half);
	a.ins(vh2, 1, vh0, 0, 8);
	a.simd(simd::orr_16b, destination, vh2, vh2);
	clear_high(destination);
}

void BlockTranslator::avx_cross(const Instruction &instruction)
{
	// vpermq and vpermpd (qwords by imm8), vpermd and vpermps (dwords by the indices in the first source): across both halves. The
	// data goes into v20 and v21 (consecutive, a table of two registers for tbl), the results into v22 and v23, then the destination.
	const Operand *operands = instruction.operands.data();
	const bool by_imm = instruction.mnemonic == Mnemonic::vpermq || instruction.mnemonic == Mnemonic::vpermpd;
	const Operand &data = by_imm ? operands[1] : operands[2];
	const uint8_t destination = operands[0].reg;
	if (data.kind == OperandKind::mem) {
		Operand low = data;
		low.size = 16;
		load_vector(vh0, low, 16);
	} else
		a.simd(simd::orr_16b, vh0, data.reg, data.reg);
	high_source(data, vh1);
	if (by_imm) {
		const unsigned imm = static_cast<unsigned>(operands[2].value) & 0xff;
		for (unsigned i = 0; i < 4; ++i) {
			const unsigned from = imm >> (2 * i) & 3;
			a.ins(i < 2 ? vh2 : vh3, i % 2, from < 2 ? vh0 : vh1, from % 2, 8);
		}
	} else {
		// Byte indices: (index & 7) * 4 in every byte of its dword, plus the byte's place.
		const uint8_t indices = operands[1].reg;
		load_high(vh3, indices);
		a.mov_imm(s0, 0x0000000700000007);
		a.simd(simd::fmov_d_x, vs1, s0);
		a.dup(vs1, vs1, 8);
		a.simd(simd::and_16b, vh2, indices, vs1);
		a.simd(simd::and_16b, vh3, vh3, vs1);
		a.mov_imm(s0, 0x0404040404040404);
		a.simd(simd::fmov_d_x, vs1, s0);
		a.dup(vs1, vs1, 8);
		a.simd(simd::mul_16b | simd::size_s, vh2, vh2, vs1);
		a.simd(simd::mul_16b | simd::size_s, vh3, vh3, vs1);
		a.mov_imm(s0, 0x0302010003020100);
		a.simd(simd::fmov_d_x, vs1, s0);
		a.dup(vs1, vs1, 8);
		a.simd(simd::add_16b, vh2, vh2, vs1);
		a.simd(simd::add_16b, vh3, vh3, vs1);
		constexpr uint32_t tbl_two = 0x4e002000;
		a.simd(tbl_two, vh2, vh0, vh2);
		a.simd(tbl_two, vh3, vh0, vh3);
	}
	store_high(vh3, destination);
	a.simd(simd::orr_16b, destination, vh2, vh2);
}

void BlockTranslator::avx_gather(const Instruction &instruction)
{
	// The gathers, one element at a time in order: where the mask element's sign bit is set, load from base + index * scale +
	// displacement, write the element into the destination and clear the mask element, both at once, so that a fault leaves the
	// elements before it gathered and their mask bits clear, as x86 does. Then the whole mask is cleared, and the destination beyond
	// the gathered elements. A masked-off element is never read.
	const Operand *operands = instruction.operands.data();
	const Operand &memory = operands[1];
	const auto index = static_cast<unsigned>(instruction.mnemonic) - static_cast<unsigned>(Mnemonic::vpgatherdd);
	const unsigned element = index & 1 ? 8 : 4, index_size = index & 2 ? 8 : 4;
	// As many elements as quadword indices, or else as the destination holds.
	const unsigned count = index_size == 8 ? memory.vector_index / 8 : instruction.vector_size / element;
	const uint8_t destination = operands[0].reg, mask = operands[2].reg, indices = memory.index;
	auto lane = [&](uint8_t into, uint8_t vector, unsigned i, unsigned size) {
		if (i < 16 / size)
			a.umov(into, vector, i, size);
		else
			a.ldr(into, state_register, int64_t(state_offset::ymm_high + 16 * vector + (i - 16 / size) * size), size);
	};
	auto set_lane = [&](uint8_t vector, unsigned i, uint8_t from) {
		if (i < 16 / element)
			a.simd(simd::ins_general | element_imm5(i, element), vector, from);
		else
			a.str(from, state_register, int64_t(state_offset::ymm_high + 16 * vector + (i - 16 / element) * element), element);
	};
	const unsigned shift = static_cast<unsigned>(__builtin_ctz(memory.scale));
	for (unsigned i = 0; i < count; ++i) {
		const Assembler::Label skip = a.label();
		lane(s2, mask, i, element);
		a.tbz(s2, static_cast<uint8_t>(element * 8 - 1), skip);
		lane(s3, indices, i, index_size);
		if (index_size == 4)
			a.sbfx(s3, s3, 0, 32);
		if (memory.base != no_register)
			a.add(s1, host_register[memory.base], s3, Shift::lsl, static_cast<uint8_t>(shift));
		else
			a.lsl_imm(s1, s3, static_cast<uint8_t>(shift));
		if (memory.value) {
			a.mov_imm(s5, static_cast<uint64_t>(memory.value));
			a.add(s1, s1, s5);
		}
		// As in address(), the segment base comes after the cut.
		if (current->address_size == 4)
			a.mov(s1, s1, false);
		if (memory.segment == Segment::fs || memory.segment == Segment::gs) {
			a.ldr(s5, state_register, memory.segment == Segment::gs ? state_offset::gs_base : state_offset::fs_base, 8);
			a.add(s1, s1, s5);
		}
		if (options.ordering == MemoryOrdering::rcpc)
			ordered_access(s0, s1, element, false);
		else {
			a.ldr(s0, s1, 0, element);
			if (options.ordering != MemoryOrdering::hardware)
				a.dmb(a64::Barrier::ishld);
		}
		set_lane(destination, i, s0);
		set_lane(mask, i, a64::zr);
		a.bind(skip);
	}
	a.simd(simd::movi_zero_2d, mask, 0);
	clear_high(mask);
	// Two singles from quadword indices fill the low 64 bits: the rest of the register is cleared.
	if (count * element == 8)
		a.simd(simd::ins_general | element_imm5(1, 8), destination, a64::zr);
	if (instruction.vector_size == 16)
		clear_high(destination);
}

void BlockTranslator::avx_variable_shift(const Instruction &instruction)
{
	// vpsllvd, vpsllvq, vpsrlvd, vpsrlvq and vpsravd: each element of the first source shifted by the element of the second. A
	// count of the element's width or more gives 0 (or the sign, vpsravd), where ushl and sshl would read only its low byte: the
	// logical ones are masked by count >> log2(width) == 0, vpsravd's count is capped at 31.
	const Operand *operands = instruction.operands.data();
	const Mnemonic mnemonic = instruction.mnemonic;
	const bool wide = instruction.vector_size == 32;
	const bool quad = mnemonic == Mnemonic::vpsllvq || mnemonic == Mnemonic::vpsrlvq;
	const bool left = mnemonic == Mnemonic::vpsllvd || mnemonic == Mnemonic::vpsllvq;
	const bool arithmetic = mnemonic == Mnemonic::vpsravd;
	const uint32_t size = quad ? simd::size_d : simd::size_s;
	const unsigned bits = quad ? 64 : 32;
	const uint8_t destination = operands[0].reg, data = operands[1].reg;
	const Operand &counts = operands[2];
	uint8_t count_low = counts.reg;
	if (counts.kind == OperandKind::mem) {
		Operand low = counts;
		low.size = 16;
		load_vector(vs0, low, 16);
		count_low = vs0;
	}
	if (wide) {
		high_source(counts, vh1);
		load_high(vh0, data);
	}
	if (arithmetic) {
		a.mov_imm(s0, 0x0000001f0000001f);
		a.simd(simd::fmov_d_x, vs3, s0);
		a.dup(vs3, vs3, 8);
	}
	for (unsigned half = 0; half < (wide ? 2u : 1u); ++half) {
		const uint8_t count = half ? vh1 : count_low, from = half ? vh0 : data, into = half ? vh3 : vh2;
		if (arithmetic) {
			a.simd(simd::umin_16b | size, vs1, count, vs3);
			a.simd(simd::neg_16b | size, vs1, vs1);
			a.simd(simd::sshl_16b | size, into, from, vs1);
			continue;
		}
		a.shift_imm(simd::ushr, vs1, count, bits, quad ? 6 : 5);
		a.simd(simd::cmeq_zero_16b | size, vs1, vs1);
		if (left)
			a.simd(simd::ushl_16b | size, into, from, count);
		else {
			a.simd(simd::neg_16b | size, vs2, count);
			a.simd(simd::ushl_16b | size, into, from, vs2);
		}
		a.simd(simd::and_16b, into, into, vs1);
	}
	if (wide)
		store_high(vh3, destination);
	a.simd(simd::orr_16b, destination, vh2, vh2);
	if (!wide)
		clear_high(destination);
}

void BlockTranslator::avx_mask(const Instruction &instruction)
{
	// The mask of each half as SSE computes it, the upper one shifted above the lower: 16 bits each for bytes, 4 for singles, 2 for
	// doubles.
	const Operand &source = instruction.operands[1];
	const unsigned bits = instruction.mnemonic == Mnemonic::pmovmskb ? 16 : instruction.mnemonic == Mnemonic::movmskps ? 4 : 2;
	Instruction half = legacy_form(instruction, 0);
	half.operands[0].reg = rax;
	half.operands[0].size = 4;
	Operand into = instruction.operands[0];
	load_high(vh0, source.reg);
	half.operands[1].reg = vh0;
	// The SSE handler writes its general register; s6 keeps the upper mask across the second run.
	const uint8_t saved = host_register[into.reg];
	half.operands[0].reg = into.reg;
	translate(half);
	a.lsl_imm(s6, saved, static_cast<uint8_t>(bits), false);
	half.operands[1].reg = source.reg;
	translate(half);
	a.orr(saved, saved, s6, Shift::lsl, 0, false);
}

void BlockTranslator::avx_lanes(const Instruction &instruction)
{
	const Operand *operands = instruction.operands.data();
	const Mnemonic mnemonic = instruction.mnemonic;
	auto low_source = [&](const Operand &operand, uint8_t scratch) {
		if (operand.kind == OperandKind::xmm) {
			a.simd(simd::orr_16b, scratch, operand.reg, operand.reg);
			return scratch;
		}
		Operand low = operand;
		low.size = 16;
		load_vector(scratch, low, 16);
		return scratch;
	};
	switch (mnemonic) {
	case Mnemonic::vinsertf128: case Mnemonic::vinserti128: {
		const uint8_t destination = operands[0].reg, first = operands[1].reg;
		const bool upper = operands[3].value & 1;
		low_source(operands[2], vh1);
		if (upper) {
			if (destination != first)
				a.simd(simd::orr_16b, destination, first, first);
			store_high(vh1, destination);
		} else {
			load_high(vh0, first);
			a.simd(simd::orr_16b, destination, vh1, vh1);
			store_high(vh0, destination);
		}
		return;
	}
	case Mnemonic::vextractf128: case Mnemonic::vextracti128: {
		const uint8_t source = operands[1].reg;
		const bool upper = operands[2].value & 1;
		uint8_t value = source;
		if (upper) {
			load_high(vh0, source);
			value = vh0;
		}
		if (operands[0].kind == OperandKind::mem) {
			Operand to = operands[0];
			to.size = 16;
			store_vector(value, to, 16);
		} else {
			if (operands[0].reg != value)
				a.simd(simd::orr_16b, operands[0].reg, value, value);
			clear_high(operands[0].reg);
		}
		return;
	}
	case Mnemonic::vperm2f128: case Mnemonic::vperm2i128: {
		const uint8_t destination = operands[0].reg;
		// The four lanes to choose from: the first source's low and high, the second's low and high.
		low_source(operands[1], vh0);
		load_high(vh1, operands[1].reg);
		low_source(operands[2], vh2);
		high_source(operands[2], vh3);
		const auto control = static_cast<unsigned>(operands[3].value);
		const uint8_t lanes[] = {vh0, vh1, vh2, vh3};
		// The upper half first, while all four lanes are still there; then the lower one into the destination.
		const unsigned upper = control >> 4;
		if (upper & 8)
			a.simd(simd::movi_zero_2d, vs0, 0);
		else
			a.simd(simd::orr_16b, vs0, lanes[upper & 3], lanes[upper & 3]);
		store_high(vs0, destination);
		if (control & 8)
			a.simd(simd::movi_zero_2d, destination, 0);
		else
			a.simd(simd::orr_16b, destination, lanes[control & 3], lanes[control & 3]);
		return;
	}
	default: {
		// The broadcasts: element 0 of the source, from memory of the element's size or a register, into every element.
		const uint8_t destination = operands[0].reg;
		const bool wide = instruction.vector_size == 32;
		const unsigned element = mnemonic == Mnemonic::vbroadcastss || mnemonic == Mnemonic::vpbroadcastd ? 4 :
			mnemonic == Mnemonic::vbroadcastsd || mnemonic == Mnemonic::vpbroadcastq ? 8 : mnemonic == Mnemonic::vpbroadcastb ? 1 :
			mnemonic == Mnemonic::vpbroadcastw ? 2 : 16;
		uint8_t source = operands[1].reg;
		if (operands[1].kind == OperandKind::mem) {
			Operand from = operands[1];
			from.size = static_cast<uint8_t>(element);
			load_vector(vh0, from, element);
			source = vh0;
		}
		if (element == 16) {
			if (destination != source)
				a.simd(simd::orr_16b, destination, source, source);
		} else
			a.dup(destination, source, element);
		if (wide)
			store_high(destination, destination);
		else
			clear_high(destination);
		return;
	}
	}
}

void BlockTranslator::avx_fma(const Instruction &instruction)
{
	// x86: 132 is op1 * op3 + op2, 213 op2 * op1 + op3, 231 op2 * op3 + op1; fmsub subtracts the addend, fnmadd negates the
	// product, fnmsub both. Arm's four-operand scalar forms compute a + n * m (fmadd), a - n * m (fmsub), -a - n * m (fnmadd) and
	// n * m - a (fnmsub), each rounded once; the vector forms only a + n * m (fmla) and a - n * m (fmls), so for fmsub and fnmsub
	// the addend is negated first, which is exact.
	// vfmaddsub (operation 4) and vfmsubadd (5) negate the addend in the even or the odd elements first, also exactly.
	const bool alternating = instruction.mnemonic >= Mnemonic::vfmaddsub132ps;
	const auto index = static_cast<unsigned>(instruction.mnemonic) -
		static_cast<unsigned>(alternating ? Mnemonic::vfmaddsub132ps : Mnemonic::vfmadd132ps);
	const unsigned type = alternating ? index % 2 : index % 4, order = alternating ? (index / 2) % 3 : (index / 4) % 3,
		operation = alternating ? 4 + index / 6 : index / 12;
	const bool scalar = type >= 2, doubles = type & 1;
	const bool wide = instruction.vector_size == 32;
	const Operand *operands = instruction.operands.data();
	const uint8_t destination = operands[0].reg;
	// The three operands as vector registers: op1 and op2 are registers; op3 is a register or memory.
	auto run = [&](uint8_t op1, uint8_t op2, uint8_t op3, uint8_t result) {
		uint8_t n, m, addend;
		switch (order) {
		case 0: n = op1; m = op3; addend = op2; break;
		case 1: n = op2; m = op1; addend = op3; break;
		default: n = op2; m = op3; addend = op1; break;
		}
		if (scalar) {
			static constexpr uint32_t forms[] = {0x1f000000, 0x1f208000, 0x1f008000, 0x1f200000};
			const uint32_t opcode = forms[operation] | (doubles ? simd::sz : 0) | uint32_t(addend) << 10;
			a.simd(opcode, vs1, n, m);
			// x86 keeps the rest of the destination (op1).
			if (result != op1)
				a.simd(simd::orr_16b, result, op1, op1);
			a.ins(result, 0, vs1, 0, doubles ? 8 : 4);
			return;
		}
		const uint32_t size = doubles ? simd::sz : 0;
		constexpr uint32_t fmla = 0x4e20cc00, fmls = 0x4ea0cc00, fneg = 0x6ea0f800;
		if (operation == 1 || operation == 3)
			a.simd(fneg | size, vs1, addend);
		else
			a.simd(simd::orr_16b, vs1, addend, addend);
		if (operation >= 4) {
			// The subtracting elements from -addend: even ones for vfmaddsub, odd ones for vfmsubadd.
			const bool even = operation == 4;
			a.simd(fneg | size, vs2, addend);
			if (doubles)
				a.ins(vs1, even ? 0 : 1, vs2, even ? 0 : 1, 8);
			else {
				a.simd(simd::movi_low_singles, vs3, 0);
				a.simd(simd::bsl_16b, vs3, even ? vs2 : vs1, even ? vs1 : vs2);
				a.simd(simd::orr_16b, vs1, vs3, vs3);
			}
		}
		a.simd((operation == 2 || operation == 3 ? fmls : fmla) | size, vs1, n, m);
		a.simd(simd::orr_16b, result, vs1, vs1);
	};
	auto third = [&](const Operand &operand, uint8_t scratch, bool high) {
		if (high)
			return high_source(operand, scratch);
		if (operand.kind == OperandKind::xmm)
			return operand.reg;
		Operand low = operand;
		if (low.size == 32)
			low.size = 16;
		load_vector(scratch, low, low.size);
		return scratch;
	};
	// Both halves of a memory operand are loaded before the destination changes (precise exceptions, as in avx()).
	if (wide) {
		const uint8_t low_third = third(operands[2], vh3, false);
		const uint8_t high_third = third(operands[2], vh2, true);
		load_high(vh0, destination);
		load_high(vh1, operands[1].reg);
		run(vh0, vh1, high_third, vh0);
		run(destination, operands[1].reg, low_third, destination);
		store_high(vh0, destination);
		return;
	}
	run(destination, operands[1].reg, third(operands[2], vh2, false), destination);
	clear_high(destination);
}

void BlockTranslator::translate(const Instruction &instruction)
{
	const Operand *operands = instruction.operands.data();
	if (string_compare_supported(instruction)) {
		string_compare(instruction);
		return;
	}
	if (instruction.vex) {
		avx(instruction);
		return;
	}
	if (x87_supported(instruction)) {
		x87(instruction);
		return;
	}
	if (instruction.lock) {
		switch (instruction.mnemonic) {
		case Mnemonic::add: case Mnemonic::sub: case Mnemonic::and_: case Mnemonic::or_: case Mnemonic::xor_: case Mnemonic::inc:
		case Mnemonic::dec: case Mnemonic::not_: case Mnemonic::neg: case Mnemonic::adc: case Mnemonic::sbb:
			locked(instruction);
			return;
		default: break;
		}
	}
	switch (instruction.mnemonic) {
	case Mnemonic::add: case Mnemonic::sub: case Mnemonic::cmp: case Mnemonic::and_: case Mnemonic::or_: case Mnemonic::xor_:
	case Mnemonic::test: case Mnemonic::adc: case Mnemonic::sbb:
		arithmetic(instruction);
		return;
	case Mnemonic::inc: case Mnemonic::dec: case Mnemonic::neg: case Mnemonic::not_: unary(instruction); return;
	case Mnemonic::shl: case Mnemonic::shr: case Mnemonic::sar: shift(instruction); return;
	case Mnemonic::rol: case Mnemonic::ror: rotate(instruction); return;
	case Mnemonic::rcl: case Mnemonic::rcr: rotate_carry(instruction); return;
	case Mnemonic::imul: case Mnemonic::mul: multiply(instruction); return;
	case Mnemonic::div: case Mnemonic::idiv: divide(instruction); return;
	case Mnemonic::bt: case Mnemonic::bts: case Mnemonic::btr: case Mnemonic::btc: bit_test(instruction); return;
	case Mnemonic::bsf: case Mnemonic::bsr: bit_scan(instruction); return;
	case Mnemonic::pause: a.emit(0xd503203fu); return; // yield
	case Mnemonic::cld: a.str(a64::zr, state_register, state_offset::direction, 4); return;
	case Mnemonic::std_: a.mov_imm(s0, 1, false); a.str(s0, state_register, state_offset::direction, 4); return;
	case Mnemonic::pushf: flags_to_stack(); return;
	case Mnemonic::popf: flags_from_stack(); return;
	case Mnemonic::lahf: flags_to_ah(); return;
	case Mnemonic::sahf: flags_from_ah(); return;
	case Mnemonic::stos: case Mnemonic::movs: string(instruction); return;
	case Mnemonic::xchg: case Mnemonic::cmpxchg: case Mnemonic::xadd: exchange(instruction); return;
	case Mnemonic::cmpxchg8b: exchange_double(instruction); return;
	case Mnemonic::cmpxchg16b: exchange_pair(instruction); return;
	case Mnemonic::movq: case Mnemonic::movd: case Mnemonic::movups: case Mnemonic::movupd: case Mnemonic::movaps:
	case Mnemonic::movapd: case Mnemonic::movdqa: case Mnemonic::movdqu: case Mnemonic::movntps: case Mnemonic::movntpd:
	case Mnemonic::movntdq: case Mnemonic::movss: case Mnemonic::movsd: case Mnemonic::movlps: case Mnemonic::movlpd:
	case Mnemonic::movhps: case Mnemonic::movhpd: case Mnemonic::movhlps: case Mnemonic::movlhps:
		sse_move(instruction);
		return;
	case Mnemonic::movmskps: case Mnemonic::movmskpd: case Mnemonic::pmovmskb: sse_mask(instruction); return;
	case Mnemonic::andps: case Mnemonic::andpd: case Mnemonic::andnps: case Mnemonic::andnpd: case Mnemonic::orps: case Mnemonic::orpd:
	case Mnemonic::xorps: case Mnemonic::xorpd: case Mnemonic::pand: case Mnemonic::pandn: case Mnemonic::por: case Mnemonic::pxor:
		sse_logic(instruction);
		return;
	case Mnemonic::addps: case Mnemonic::addpd: case Mnemonic::addss: case Mnemonic::addsd: case Mnemonic::subps: case Mnemonic::subpd:
	case Mnemonic::subss: case Mnemonic::subsd: case Mnemonic::mulps: case Mnemonic::mulpd: case Mnemonic::mulss: case Mnemonic::mulsd:
	case Mnemonic::divps: case Mnemonic::divpd: case Mnemonic::divss: case Mnemonic::divsd: case Mnemonic::sqrtps: case Mnemonic::sqrtpd:
	case Mnemonic::sqrtss: case Mnemonic::sqrtsd: case Mnemonic::minps: case Mnemonic::minpd: case Mnemonic::minss: case Mnemonic::minsd:
	case Mnemonic::maxps: case Mnemonic::maxpd: case Mnemonic::maxss: case Mnemonic::maxsd:
		sse_arithmetic(instruction);
		return;
	case Mnemonic::cmpps: case Mnemonic::cmppd: case Mnemonic::cmpss: case Mnemonic::cmpsd: sse_compare(instruction); return;
	case Mnemonic::rcpps: case Mnemonic::rsqrtps: case Mnemonic::rcpss: case Mnemonic::rsqrtss: sse_reciprocal(instruction); return;
	case Mnemonic::maskmovdqu: avx_masked(instruction); return;
	case Mnemonic::andn: case Mnemonic::bextr: case Mnemonic::blsi: case Mnemonic::blsmsk: case Mnemonic::blsr: case Mnemonic::tzcnt:
	case Mnemonic::lzcnt: case Mnemonic::bzhi: case Mnemonic::mulx: case Mnemonic::pdep: case Mnemonic::pext: case Mnemonic::rorx:
	case Mnemonic::sarx: case Mnemonic::shlx: case Mnemonic::shrx:
		bmi(instruction);
		return;
	case Mnemonic::comiss: case Mnemonic::comisd: case Mnemonic::ucomiss: case Mnemonic::ucomisd: sse_ordered_compare(instruction); return;
	case Mnemonic::cvtsi2ss: case Mnemonic::cvtsi2sd: case Mnemonic::cvtss2si: case Mnemonic::cvttss2si: case Mnemonic::cvtsd2si:
	case Mnemonic::cvttsd2si: case Mnemonic::cvtss2sd: case Mnemonic::cvtsd2ss: case Mnemonic::cvtdq2ps: case Mnemonic::cvtdq2pd:
	case Mnemonic::cvtps2dq: case Mnemonic::cvttps2dq: case Mnemonic::cvtpd2dq: case Mnemonic::cvttpd2dq: case Mnemonic::cvtps2pd:
	case Mnemonic::cvtpd2ps:
		sse_convert(instruction);
		return;
	case Mnemonic::paddb: case Mnemonic::paddw: case Mnemonic::paddd: case Mnemonic::paddq: case Mnemonic::psubb: case Mnemonic::psubw:
	case Mnemonic::psubd: case Mnemonic::psubq: case Mnemonic::paddsb: case Mnemonic::paddsw: case Mnemonic::paddusb:
	case Mnemonic::paddusw: case Mnemonic::psubsb: case Mnemonic::psubsw: case Mnemonic::psubusb: case Mnemonic::psubusw:
	case Mnemonic::pmullw: case Mnemonic::pmulhw: case Mnemonic::pmulhuw: case Mnemonic::pmuludq: case Mnemonic::pmaddwd:
	case Mnemonic::pcmpeqb: case Mnemonic::pcmpeqw: case Mnemonic::pcmpeqd: case Mnemonic::pcmpgtb: case Mnemonic::pcmpgtw:
	case Mnemonic::pcmpgtd: case Mnemonic::pavgb: case Mnemonic::pavgw: case Mnemonic::pminub: case Mnemonic::pmaxub:
	case Mnemonic::pminsw: case Mnemonic::pmaxsw: case Mnemonic::psadbw:
		sse_integer(instruction);
		return;
	case Mnemonic::psllw: case Mnemonic::pslld: case Mnemonic::psllq: case Mnemonic::psrlw: case Mnemonic::psrld: case Mnemonic::psrlq:
	case Mnemonic::psraw: case Mnemonic::psrad: case Mnemonic::psrldq: case Mnemonic::pslldq:
		sse_shift(instruction);
		return;
	case Mnemonic::addsubps: case Mnemonic::addsubpd: case Mnemonic::haddps: case Mnemonic::haddpd: case Mnemonic::hsubps:
	case Mnemonic::hsubpd: case Mnemonic::movddup: case Mnemonic::movsldup: case Mnemonic::movshdup: case Mnemonic::lddqu:
		sse3(instruction);
		return;
	case Mnemonic::pshufb: case Mnemonic::phaddw: case Mnemonic::phaddd: case Mnemonic::phaddsw: case Mnemonic::pmaddubsw:
	case Mnemonic::phsubw: case Mnemonic::phsubd: case Mnemonic::phsubsw: case Mnemonic::psignb: case Mnemonic::psignw:
	case Mnemonic::psignd: case Mnemonic::pmulhrsw: case Mnemonic::pabsb: case Mnemonic::pabsw: case Mnemonic::pabsd:
	case Mnemonic::palignr:
		ssse3(instruction);
		return;
	case Mnemonic::pblendvb: case Mnemonic::blendvps: case Mnemonic::blendvpd: case Mnemonic::ptest: case Mnemonic::pmovsxbw:
	case Mnemonic::pmovsxbd: case Mnemonic::pmovsxbq: case Mnemonic::pmovsxwd: case Mnemonic::pmovsxwq: case Mnemonic::pmovsxdq:
	case Mnemonic::pmovzxbw: case Mnemonic::pmovzxbd: case Mnemonic::pmovzxbq: case Mnemonic::pmovzxwd: case Mnemonic::pmovzxwq:
	case Mnemonic::pmovzxdq: case Mnemonic::pmuldq: case Mnemonic::pcmpeqq: case Mnemonic::movntdqa: case Mnemonic::packusdw:
	case Mnemonic::pminsb: case Mnemonic::pminsd: case Mnemonic::pminuw: case Mnemonic::pminud: case Mnemonic::pmaxsb:
	case Mnemonic::pmaxsd: case Mnemonic::pmaxuw: case Mnemonic::pmaxud: case Mnemonic::pmulld: case Mnemonic::phminposuw:
	case Mnemonic::roundps: case Mnemonic::roundpd: case Mnemonic::roundss: case Mnemonic::roundsd: case Mnemonic::blendps:
	case Mnemonic::blendpd: case Mnemonic::pblendw: case Mnemonic::pextrb: case Mnemonic::pextrw: case Mnemonic::pextrd:
	case Mnemonic::pextrq: case Mnemonic::extractps: case Mnemonic::pinsrb: case Mnemonic::pinsrw: case Mnemonic::pinsrd:
	case Mnemonic::pinsrq: case Mnemonic::insertps: case Mnemonic::dpps: case Mnemonic::dppd: case Mnemonic::mpsadbw:
		sse41(instruction);
		return;
	case Mnemonic::pcmpgtq: {
		const uint8_t source = vector_source(operands[1], vs0);
		a.simd(simd::cmgt_16b | simd::size_d, operands[0].reg, operands[0].reg, source);
		return;
	}
	case Mnemonic::crc32: {
		// x86's crc32 is CRC-32C, bit-reflected, as Arm's crc32c: the accumulator in the low 32 bits, the result zero-extended.
		const unsigned size = operands[1].size;
		const uint8_t data = read(operands[1], s1);
		const uint8_t accumulator = host_register[operands[0].reg];
		static constexpr uint32_t forms[] = {0x1ac05000, 0x1ac05400, 0x1ac05800, 0x9ac05c00};
		const uint32_t opcode = forms[size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3];
		a.simd(opcode, s0, accumulator, data);
		a.mov(accumulator, s0, false);
		return;
	}
	case Mnemonic::popcnt: {
		// cnt on the bytes and addv; ZF from the source, CF, OF, SF, AF and PF clear.
		const unsigned size = operands[1].size;
		const uint8_t value = read(operands[1], s1, size == 8);
		a.simd(simd::fmov_d_x, vs0, value);
		a.simd(simd::cnt_8b, vs0, vs0);
		a.simd(simd::addv_8b, vs0, vs0);
		a.umov(s0, vs0, 0, 1);
		if (flags_wanted(all_flags)) {
			a.sub_imm(s2, value, 0, false, size == 8, true);
			a.cset(s2, Cond::eq);
			a.lsl_imm(s2, s2, 30, false);
			// C set: the inverse of a clear CF.
			a.orr_imm(s2, s2, uint64_t(1) << 29, false);
			a.msr_nzcv(s2);
			carry_inverted = true;
			if (flags_wanted(PF | AF)) {
				a.mov_imm(parity_register, 1);
				a.mov(adjust_register, parity_register);
			}
		}
		write(operands[0], s0);
		return;
	}
	case Mnemonic::packsswb: case Mnemonic::packssdw: case Mnemonic::packuswb: case Mnemonic::punpcklbw: case Mnemonic::punpcklwd:
	case Mnemonic::punpckldq: case Mnemonic::punpcklqdq: case Mnemonic::punpckhbw: case Mnemonic::punpckhwd: case Mnemonic::punpckhdq:
	case Mnemonic::punpckhqdq: case Mnemonic::unpcklps: case Mnemonic::unpcklpd: case Mnemonic::unpckhps: case Mnemonic::unpckhpd:
	case Mnemonic::pshufd: case Mnemonic::pshuflw: case Mnemonic::pshufhw: case Mnemonic::shufps: case Mnemonic::shufpd:
		sse_shuffle(instruction);
		return;
	case Mnemonic::ldmxcsr:
		// The whole value is MXCSR, whose upper half is reserved: #GP for a bit set there. FPCR and FPSR follow it.
		load_memory(s0, operands[0], 4);
		a.lsr_imm(s1, s0, 16);
		a.cbnz(s1, runtime_exit(ExitReason::fault));
		a.str(s0, state_register, state_offset::mxcsr, 4);
		load_mxcsr(a, s0, s1, s2);
		return;
	case Mnemonic::stmxcsr:
		store_mxcsr_flags(a, s0, s1, s2);
		store_memory(s0, operands[0], 4);
		return;
	case Mnemonic::mov: {
		const Operand &target = operands[0], &source = operands[1];
		if (target.kind == OperandKind::reg && target.reg < high_byte_base && target.size >= 4) {
			const uint8_t reg = host_register[target.reg];
			if (source.kind == OperandKind::mem) {
				load_memory(reg, source, target.size);
				return;
			}
			const uint8_t value = read(source, reg);
			if (value != reg)
				a.mov(reg, value, target.size == 8);
			else if (target.size == 4 && source.kind == OperandKind::reg)
				a.mov(reg, value, false);
			return;
		}
		write(target, read(source, s0));
		return;
	}
	case Mnemonic::movzx: case Mnemonic::movsx: case Mnemonic::movsxd: {
		// Into a full-width register directly: the W or X form of the extension writes all of it.
		const Operand &target = operands[0];
		const bool direct = target.size >= 4 && target.reg < high_byte_base;
		const uint8_t value = direct ? host_register[target.reg] : s0;
		if (instruction.mnemonic == Mnemonic::movzx) {
			const uint8_t read_into = read(operands[1], value, false);
			if (direct && read_into != value)
				a.mov(value, read_into, false);
		} else
			read_signed(operands[1], value, target.size);
		if (!direct)
			write(target, value);
		return;
	}
	case Mnemonic::lea: effective_address(s0, operands[1], operands[0].size == 8); write(operands[0], s0); return;
	// push rsp stores RSP as it was, and str with writeback cannot store its own base.
	case Mnemonic::push: push_value(read(operands[0], s0, operands[0].reg != rsp)); return;
	case Mnemonic::pop:
		if (operands[0].kind == OperandKind::mem) {
			// The address counts from RSP after the pop, which moves only once the store is done.
			Operand target = operands[0];
			if (target.base == rsp)
				target.value += 8;
			load_stack(s0, host_register[rsp]);
			write(target, s0);
			a.add_imm(host_register[rsp], host_register[rsp], 8);
			return;
		}
		pop_value(s0);
		write(operands[0], s0);
		return;
	// The prefetch hints do nothing: their address is not even computed, so none can fault.
	case Mnemonic::nop: case Mnemonic::prefetch: case Mnemonic::prefetchw: case Mnemonic::prefetchwt1: return;
	case Mnemonic::cbw: {
		const uint8_t size = instruction.operand_size;
		const uint8_t reg = host_register[rax];
		if (size == 8)
			a.sbfx(reg, reg, 0, 32);
		else if (size == 4)
			a.sbfx(reg, reg, 0, 16, false);
		else {
			a.sbfx(s0, reg, 0, 8, false);
			a.bfi(reg, s0, 0, 16);
		}
		return;
	}
	case Mnemonic::cwd: {
		const uint8_t size = instruction.operand_size;
		if (size == 8)
			a.asr_imm(host_register[rdx], host_register[rax], 63);
		else if (size == 4)
			a.asr_imm(host_register[rdx], host_register[rax], 31, false);
		else {
			a.sbfx(s0, host_register[rax], 15, 1, false);
			a.bfi(host_register[rdx], s0, 0, 16);
		}
		return;
	}
	case Mnemonic::leave:
		load_stack(s0, host_register[rbp]);
		a.add_imm(host_register[rsp], host_register[rbp], 8);
		a.mov(host_register[rbp], s0);
		return;
	case Mnemonic::setcc:
		if ((instruction.condition >> 1) == 5) {
			// PF: even parity of the low byte of the last result.
			a.eor(s0, parity_register, parity_register, Shift::lsr, 4, false);
			a.eor(s0, s0, s0, Shift::lsr, 2, false);
			a.eor(s0, s0, s0, Shift::lsr, 1, false);
			a.and_imm(s0, s0, 1, false);
			if (!(instruction.condition & 1))
				a.eor_imm(s0, s0, 1, false);
		} else
			a.cset(s0, condition(instruction.condition));
		write(operands[0], s0);
		return;
	case Mnemonic::cmovcc: {
		const Operand &target = operands[0];
		const uint8_t value = read(operands[1], s1);
		const uint8_t current_value = read(target, s0);
		const Cond cond = condition(instruction.condition);
		if (target.size >= 4)
			a.csel(host_register[target.reg], value, current_value, cond, target.size == 8);
		else {
			a.csel(s2, value, current_value, cond, false);
			write(target, s2);
		}
		return;
	}
	case Mnemonic::jcc: {
		normalize_carry();
		const uint64_t target = static_cast<uint64_t>(operands[0].value);
		if ((instruction.condition >> 1) == 5) {
			a.eor(s0, parity_register, parity_register, Shift::lsr, 4, false);
			a.eor(s0, s0, s0, Shift::lsr, 2, false);
			a.eor(s0, s0, s0, Shift::lsr, 1, false);
			const Assembler::Label not_taken = a.label();
			// Bit 0 clear: even parity, PF set.
			if (instruction.condition & 1)
				a.tbz(s0, 0, not_taken);
			else
				a.tbnz(s0, 0, not_taken);
			exit_to(target);
			a.bind(not_taken);
			exit_to(next_address);
			return;
		}
		const Assembler::Label taken = a.label();
		a.b(condition(instruction.condition), taken);
		exit_to(next_address);
		a.bind(taken);
		exit_to(target);
		return;
	}
	case Mnemonic::jmp:
		normalize_carry();
		if (operands[0].kind == OperandKind::rel) {
			exit_to(static_cast<uint64_t>(operands[0].value));
			return;
		}
		a.mov(address_register, read(operands[0], address_register));
		exit_indirect();
		return;
	case Mnemonic::call: {
		normalize_carry();
		if (operands[0].kind == OperandKind::rel) {
			a.mov_imm(s0, next_address);
			push_value(s0);
			exit_to(static_cast<uint64_t>(operands[0].value));
			return;
		}
		// The target first: its operand may name RSP.
		const uint8_t target = read(operands[0], s3);
		a.mov(s3, target);
		a.mov_imm(s0, next_address);
		push_value(s0);
		a.mov(address_register, s3);
		exit_indirect();
		return;
	}
	case Mnemonic::ret:
		normalize_carry();
		pop_value(address_register);
		if (instruction.count == 1 && operands[0].value)
			a.add_imm(host_register[rsp], host_register[rsp], static_cast<uint32_t>(operands[0].value & 0xffff));
		exit_indirect();
		return;
	case Mnemonic::int3: normalize_carry(); exit_with(ExitReason::breakpoint, next_address - instruction.length); return;
	// The runtime stops with FaultKind::fast_fail (ExitReason::cpuid, which it answers).
	case Mnemonic::int_: normalize_carry(); exit_with(ExitReason::cpuid, next_address - instruction.length); return;
	case Mnemonic::syscall: normalize_carry(); exit_with(ExitReason::syscall, next_address); return;
	case Mnemonic::hlt: case Mnemonic::ud2:
		normalize_carry();
		exit_with(ExitReason::fault, next_address - instruction.length);
		return;
	default: throw std::logic_error("no translation for a supported instruction");
	}
}

TranslatedBlock BlockTranslator::run(std::span<const uint8_t> code, uint64_t address)
{
	std::vector<Instruction> instructions;
	size_t at = 0;
	bool ended = false;
	while (at < code.size() && instructions.size() < options.max_instructions) {
		const Instruction instruction = decode(code.subspan(at), address + at);
		if (instruction.mnemonic == Mnemonic::invalid || !in_block(instruction))
			break;
		instructions.push_back(instruction);
		at += instruction.length;
		if (ends_block(instruction.mnemonic)) {
			ended = true;
			break;
		}
	}
	// Which flags each instruction must produce: those a later one reads before another defines them, all at the end.
	std::vector<uint32_t> live(instructions.size());
	uint32_t needed = all_flags;
	for (size_t i = instructions.size(); i-- > 0;) {
		live[i] = needed;
		const FlagEffect effect = flag_effect(instructions[i]);
		needed = (needed & ~effect.defines) | effect.uses;
	}
	block.guest_start = address;
	next_address = address;
	marks.reserve(3 * instructions.size() + 8);
	uint64_t rip = address;
	size_t region_last = 0;
	// The end of the x87 run i is in, and where its fast form goes on.
	size_t run_end = 0;
	Assembler::Label run_done{};
	for (size_t i = 0; i < instructions.size(); ++i) {
		current = &instructions[i];
		next_address = rip + current->length;
		mark(here());
		if (!region && i >= run_end && x87_supported(*current)) {
			X87Run run = plan_x87_run(instructions, i);
			while (run.length) {
				const Assembler::Label slow = a.label();
				run_done = a.label();
				normalize_carry();
				live_after = live[i + run.length - 1];
				next_address = rip;
				if (x87_run(instructions, i, run, slow, run_done)) {
					a.bind(slow);
					run_end = i + run.length;
					constant_valid = false;
					break;
				}
				run = plan_x87_run(instructions, i, run.length - 1);
			}
			next_address = rip + current->length;
			mark(here());
		}
		live_after = live[i];
		if (!region && x87_calls_core(*current)) {
			// To the end of the run, or before the next one.
			size_t end = i < run_end ? run_end : i + 1;
			while (i >= run_end && end < instructions.size() && x87_supported(instructions[end]) && !plan_x87_run(instructions, end).length)
				++end;
			region_last = last_core_call(std::span(instructions).first(end), i);
			if (region_last != i) {
				normalize_carry();
				save_for_core(a);
				region = true;
				mark(here());
			}
		}
		alignment = operand_alignment(*current);
		translate(*current);
		forget_written(*current);
		if (region && i == region_last) {
			restore_after_core(a);
			region = false;
			mark(here());
		}
		if (i + 1 == run_end) {
			a.bind(run_done);
			// Neither form need leave constant_register as the other does.
			constant_valid = false;
		}
		rip = next_address;
	}
	if (!ended) {
		// These words belong to no instruction before them.
		current = nullptr;
		mark(here());
		normalize_carry();
		// The next instruction is not translated: cpuid and xgetbv go to the runtime's answers, x87 in the x87_measure build to the
		// runtime's x87 core, unsupported or invalid stops here, a full block falls through to the next.
		const Instruction next = at < code.size() ? decode(code.subspan(at), rip) : Instruction{};
		if (instructions.size() >= options.max_instructions && next.mnemonic != Mnemonic::invalid && in_block(next))
			exit_to(rip);
		else if (next.mnemonic != Mnemonic::invalid && x87_supported(next))
			exit_with(ExitReason::x87, rip);
		else if (next.mnemonic == Mnemonic::cpuid || next.mnemonic == Mnemonic::xgetbv || xsave_supported(next))
			exit_with(ExitReason::cpuid, rip);
		else
			exit_with(ExitReason::unsupported, rip);
	}
	finish_exits();
	encode_origins();
	a.finish();
	block.code = std::move(a.words);
	block.guest_size = static_cast<uint32_t>(rip - address);
	block.instructions = static_cast<uint32_t>(instructions.size());
	++stats.blocks;
	stats.guest_instructions += instructions.size();
	stats.host_words += block.code.size();
	return std::move(block);
}

}

namespace {

// Reads what BlockTranslator::encode_origins wrote, one range at a time.
class OriginReader {
public:
	explicit OriginReader(std::span<const uint8_t> bytes) : bytes(bytes) {}
	// The range from word start on for words words; false at the end, or where the bytes make no sense.
	bool next()
	{
		if (at == bytes.size() || !valid)
			return false;
		start += words;
		const uint64_t head = get();
		origin.state = static_cast<Origin::State>(head & 3);
		origin.write = head >> 2 & 1;
		words = static_cast<uint32_t>(head >> 3);
		origin.guest += static_cast<uint32_t>(get_signed());
		origin.restart = origin.state == Origin::State::fast_x87 ? start + static_cast<uint32_t>(get_signed()) : 0;
		return valid;
	}
	bool valid = true;
	uint32_t start = 0, words = 0;
	Origin origin;

private:
	std::span<const uint8_t> bytes;
	size_t at = 0;
	uint64_t get()
	{
		uint64_t value = 0;
		for (unsigned shift = 0; shift < 35; shift += 7) {
			if (at == bytes.size())
				break;
			const uint8_t byte = bytes[at++];
			value |= uint64_t(byte & 0x7f) << shift;
			if (!(byte & 0x80))
				return value;
		}
		valid = false;
		return 0;
	}
	int64_t get_signed()
	{
		const uint64_t value = get();
		return static_cast<int64_t>(value >> 1 ^ (0 - (value & 1)));
	}
};

}

std::optional<Origin> find_origin(std::span<const uint8_t> origins, uint32_t word)
{
	OriginReader reader(origins);
	while (reader.next())
		if (word - reader.start < reader.words)
			return reader.origin;
	return std::nullopt;
}

bool origins_cover(std::span<const uint8_t> origins, uint32_t words, uint32_t guest_size)
{
	OriginReader reader(origins);
	uint64_t covered = 0;
	while (reader.next()) {
		covered += reader.words;
		if (covered > words || reader.origin.guest > guest_size || reader.origin.restart >= words)
			return false;
	}
	return reader.valid && covered == words;
}

unsigned operand_alignment(const Instruction &instruction)
{
	const auto memory = std::find_if(instruction.operands.begin(), instruction.operands.end(),
		[](const Operand &operand) { return operand.kind == OperandKind::mem; });
	if (memory == instruction.operands.end())
		return 0;
	switch (instruction.mnemonic) {
	case Mnemonic::cmpxchg16b: case Mnemonic::movaps: case Mnemonic::movapd: case Mnemonic::movdqa: case Mnemonic::movntps:
	case Mnemonic::movntpd: case Mnemonic::movntdq: case Mnemonic::movntdqa:
		return memory->size;
	case Mnemonic::movups: case Mnemonic::movupd: case Mnemonic::movdqu: case Mnemonic::lddqu: case Mnemonic::pcmpestrm:
	case Mnemonic::pcmpestri: case Mnemonic::pcmpistrm: case Mnemonic::pcmpistri:
		return 0;
	default:
		return !instruction.vex && instruction.mnemonic >= sse_first && instruction.mnemonic <= sse_last && memory->size == 16 ? 16 : 0;
	}
}

bool writes_memory(const Instruction &instruction)
{
	const Operand &operand = instruction.operands[0];
	switch (instruction.mnemonic) {
	// At [rdi], which is no operand of theirs.
	case Mnemonic::maskmovdqu: case Mnemonic::vmaskmovdqu: return true;
	case Mnemonic::fst: case Mnemonic::fstp: case Mnemonic::fist: case Mnemonic::fistp: case Mnemonic::fisttp: case Mnemonic::fnstcw:
	case Mnemonic::fnstsw: case Mnemonic::fnstenv: case Mnemonic::fnsave:
		return operand.kind == OperandKind::mem;
	// These read their first operand only.
	case Mnemonic::cmp: case Mnemonic::test: case Mnemonic::bt: case Mnemonic::mul: case Mnemonic::imul: case Mnemonic::div:
	case Mnemonic::idiv: case Mnemonic::ldmxcsr: case Mnemonic::jmp:
	case Mnemonic::push: case Mnemonic::pop: case Mnemonic::call:
		return false;
	default: return operand.kind == OperandKind::mem && operand.size && !x87_supported(instruction);
	}
}

bool translates(const Instruction &instruction)
{
	return supported(instruction) || x87_supported(instruction) || instruction.mnemonic == Mnemonic::cpuid ||
		instruction.mnemonic == Mnemonic::xgetbv || string_compare_supported(instruction) || xsave_supported(instruction);
}

TranslatedBlock translate_block(std::span<const uint8_t> code, uint64_t address, const TranslatorOptions &options,
	TranslationStats &stats)
{
	BlockTranslator translator(options, stats);
	return translator.run(code, address);
}

std::vector<uint32_t> enter_trampoline(bool restore_host_fpcr)
{
	Assembler a;
	// enter(x0 = state, x1 = code). The frame keeps the host's callee-saved registers: x19-x28, x29, x30 and the low halves of v8-v15
	// AAPCS64 asks for, kept whole here since x64 code expects all of XMM6-XMM15 preserved across calls.
	a.stp_pre(29, 30, a64::sp, -224);
	a.mov_sp(29, a64::sp);
	a.stp(19, 20, a64::sp, 16);
	a.stp(21, 22, a64::sp, 32);
	a.stp(23, 24, a64::sp, 48);
	a.stp(25, 26, a64::sp, 64);
	a.stp(27, 28, a64::sp, 80);
	a.stp_q(8, 9, a64::sp, 96);
	a.stp_q(10, 11, a64::sp, 128);
	a.stp_q(12, 13, a64::sp, 160);
	a.stp_q(14, 15, a64::sp, 192);
	a.mov(state_register, 0);
	// MSR FPCR costs more than the rest of the entry: it is skipped when FPCR already holds what MXCSR asks for, as it does in a vCPU
	// from the second run on. NZCV is free here: it is loaded below.
	a.mrs_fpcr(s0);
	if (restore_host_fpcr)
		a.str(s0, state_register, state_offset::host_fpcr, 8);
	a.ldr(s1, state_register, state_offset::mxcsr, 4);
	fpcr_from_mxcsr(a, s2, s1, s3);
	const Assembler::Label same_fpcr = a.label(), same_fpsr = a.label();
	a.sub(a64::zr, s0, s2, Shift::lsl, 0, true, true);
	a.b(Cond::eq, same_fpcr);
	a.msr_fpcr(s2);
	a.bind(same_fpcr);
	fpsr_from_mxcsr(a, s2, s1, s3);
	a.mrs_fpsr(s0);
	a.sub(a64::zr, s0, s2, Shift::lsl, 0, true, true);
	a.b(Cond::eq, same_fpsr);
	a.msr_fpsr(s2);
	a.bind(same_fpsr);
	load_vectors(a);
	a.mov_sp(s0, a64::sp);
	a.str(s0, state_register, state_offset::host_frame, 8);
	a.mov(address_register, 1);
	a.ldr(s0, state_register, state_offset::nzcv, 8);
	a.msr_nzcv(s0);
	a.ldr(parity_register, state_register, state_offset::parity_source, 8);
	a.ldr(adjust_register, state_register, state_offset::adjust_source, 8);
	for (uint8_t reg = 0; reg < 16; ++reg)
		a.ldr(host_register[reg], state_register, static_cast<int64_t>(state_offset::gpr + 8 * reg), 8);
	a.br(address_register);
	a.finish();
	return a.words;
}

void load_registers(HostRegisters &registers, const CpuState &state)
{
	for (uint8_t reg = 0; reg < 16; ++reg)
		registers.x[host_register[reg]] = state.gpr[reg];
	registers.x[parity_register] = state.parity_source;
	registers.x[adjust_register] = state.adjust_source;
	registers.nzcv = state.nzcv;
}

void leave_translated_code(HostRegisters &registers, uint64_t state, ExitReason reason, uint64_t info)
{
	registers.x[state_register] = state;
	registers.x[s0] = static_cast<uint32_t>(reason);
	registers.x[s1] = info;
}

std::vector<uint32_t> exit_trampoline(bool restore_host_fpcr)
{
	Assembler a;
	// w9: the reason; x10: the exit's detail.
	a.str(s0, state_register, state_offset::exit_reason, 4);
	a.str(s1, state_register, state_offset::exit_info, 8);
	for (uint8_t reg = 0; reg < 16; ++reg)
		a.str(host_register[reg], state_register, static_cast<int64_t>(state_offset::gpr + 8 * reg), 8);
	a.mrs_nzcv(s0);
	a.str(s0, state_register, state_offset::nzcv, 8);
	a.str(parity_register, state_register, state_offset::parity_source, 8);
	a.str(adjust_register, state_register, state_offset::adjust_source, 8);
	store_vectors(a);
	store_mxcsr_flags(a, s0, s2, s3);
	if (restore_host_fpcr) {
		a.ldr(s0, state_register, state_offset::host_fpcr, 8);
		a.msr_fpcr(s0);
	}
	a.ldr(s0, state_register, state_offset::host_frame, 8);
	a.mov_sp(a64::sp, s0);
	a.ldr(0, state_register, state_offset::exit_reason, 4);
	a.ldp(19, 20, a64::sp, 16);
	a.ldp(21, 22, a64::sp, 32);
	a.ldp(23, 24, a64::sp, 48);
	a.ldp(25, 26, a64::sp, 64);
	a.ldp(27, 28, a64::sp, 80);
	a.ldp_q(8, 9, a64::sp, 96);
	a.ldp_q(10, 11, a64::sp, 128);
	a.ldp_q(12, 13, a64::sp, 160);
	a.ldp_q(14, 15, a64::sp, 192);
	a.ldp_post(29, 30, a64::sp, 224);
	a.ret();
	a.finish();
	return a.words;
}

std::vector<uint32_t> guest_core_gate(uint64_t entry)
{
	Assembler a;
	a.str(30, state_register, state_offset::core_return, 8);
	save_for_core(a);
	a.mov(0, state_register);
	a.mov(1, s0);
	a.mov(2, address_register);
	a.mov_imm(address_register, entry);
	a.blr(address_register);
	a.mov(s0, 0);
	restore_after_core(a);
	a.ret();
	a.finish();
	return a.words;
}

namespace {

// Goes on with translated code at the guest address in address_register through the lookup table, or exits with a lookup miss.
void branch_to_guest(Assembler &a)
{
	const Assembler::Label miss = a.label();
	a.ldr(s5, state_register, state_offset::lookup_table, 8);
	a.ubfx(s0, address_register, 0, lookup_bits);
	a.add(s5, s5, s0, Shift::lsl, 4);
	a.ldp(s1, s2, s5, 0);
	a.eor(s1, s1, address_register);
	a.cbnz(s1, miss);
	a.br(s2);
	a.bind(miss);
	a.str(address_register, state_register, state_offset::rip, 8);
	a.mov_imm(s0, static_cast<uint32_t>(ExitReason::lookup_miss), false);
	a.ldr(address_register, state_register, state_offset::exit_trampoline, 8);
	a.br(address_register);
}

}

std::vector<uint32_t> native_thunk(uint64_t function, unsigned integer_arguments)
{
	if (integer_arguments > 8)
		throw std::invalid_argument("native thunks take up to eight integer arguments");
	Assembler a;
	// RSP for a native function that calls back into the guest.
	a.str(host_register[rsp], state_register, static_cast<int64_t>(state_offset::gpr + 8 * rsp), 8);
	// Arguments five to eight: on the x64 stack above the return address and the 32-byte home area; AAPCS64 takes them in x4-x7.
	for (unsigned i = 4; i < integer_arguments; ++i)
		a.ldr(static_cast<uint8_t>(i), host_register[rsp], static_cast<int64_t>(8 + 32 + 8 * (i - 4)), 8);
	// The function sees the guest's XMM registers and MXCSR in CpuState and runs with the host's FPCR. XMM6-XMM15 are callee-saved for
	// x64 and only the low halves of v8-v15 are for AAPCS64: they come back from CpuState, where a guest callback leaves them as it
	// found them. XMM0 is the function's floating-point result.
	store_vectors(a);
	store_mxcsr_flags(a, s0, s1, s2);
	a.ldr(s0, state_register, state_offset::host_fpcr, 8);
	a.msr_fpcr(s0);
	a.mov_imm(address_register, function);
	a.blr(address_register);
	a.mov(host_register[rax], 0);
	load_vectors(a, 6);
	load_mxcsr(a, s0, s1, s2);
	// A native function that ended the guest (ExitProcess) asked for a stop; otherwise return as ret does.
	const Assembler::Label stop = a.label();
	a.ldr(s0, state_register, state_offset::stop_requested, 4);
	a.cbnz(s0, stop, false);
	a.ldr_post(address_register, host_register[rsp], 8);
	branch_to_guest(a);
	a.bind(stop);
	a.ldr_post(address_register, host_register[rsp], 8);
	a.str(address_register, state_register, state_offset::rip, 8);
	a.mov_imm(s0, static_cast<uint32_t>(ExitReason::stopped), false);
	a.ldr(address_register, state_register, state_offset::exit_trampoline, 8);
	a.br(address_register);
	a.finish();
	return a.words;
}

// Native ARM64EC code shares FPCR with the x64 code around it: the rounding mode and FZ are the one state that MXCSR and FPCR are on
// Windows. AH and FIZ are this translator's own, for x86's NaNs, min and max and DAZ; Arm code expects them clear, so they are cleared
// on the way into native code and set again (FIZ from MXCSR.DAZ) on the way back.
namespace {

void clear_x86_fpcr(Assembler &a)
{
	a.mrs_fpcr(s5);
	a.and_imm(s5, s5, ~uint64_t(3));
	a.msr_fpcr(s5);
}

void set_x86_fpcr(Assembler &a)
{
	a.mrs_fpcr(s5);
	a.orr_imm(s5, s5, 2);
	a.ldr(s1, state_register, state_offset::mxcsr, 4);
	a.ubfx(s1, s1, 6, 1, false);
	a.bfi(s5, s1, 0, 1);
	a.msr_fpcr(s5);
}

}

std::vector<uint32_t> arm64ec_entry(uint64_t function, uint64_t thunk)
{
	Assembler a;
	clear_x86_fpcr(a);
	// As Windows enters an entry thunk: the x64 return address in x30, where the thunk keeps it for __os_arm64x_dispatch_ret, RSP past
	// it in sp and in x4, from which the thunk reads stack arguments, and the function in x9.
	a.ldr_post(30, host_register[rsp], 8);
	a.mov_sp(a64::sp, host_register[rsp]);
	a.mov(4, host_register[rsp]);
	a.mov_imm(9, function);
	a.mov_imm(address_register, thunk);
	a.br(address_register);
	a.finish();
	return a.words;
}

std::vector<uint32_t> arm64ec_resume(uint64_t address)
{
	Assembler a;
	// The x64 ret popped the address; native code finds its stack where it left it, RSP past the address, and RAX in x8.
	clear_x86_fpcr(a);
	a.mov_sp(a64::sp, host_register[rsp]);
	a.mov_imm(address_register, address);
	a.br(address_register);
	a.finish();
	return a.words;
}

std::vector<uint32_t> arm64ec_dispatch_ret()
{
	Assembler a;
	// sp, not x28: a callback in between moved RSP, and only sp comes back through native code.
	a.mov_sp(host_register[rsp], a64::sp);
	a.mov(address_register, 30);
	set_x86_fpcr(a);
	branch_to_guest(a);
	a.finish();
	return a.words;
}

std::vector<uint32_t> arm64ec_dispatch_call()
{
	Assembler a;
	// One word, the native return address, pushed below sp: the exit thunk's home area and stack arguments start right above it.
	a.sub_imm(host_register[rsp], a64::sp, 8);
	a.str(30, host_register[rsp], 0, 8);
	a.mov(address_register, 9);
	set_x86_fpcr(a);
	branch_to_guest(a);
	a.finish();
	return a.words;
}

std::vector<uint32_t> arm64ec_check_icall(std::span<const std::pair<uint64_t, uint64_t>> native)
{
	Assembler a;
	const Assembler::Label is_native = a.label();
	for (const auto &[start, end] : native) {
		const Assembler::Label next = a.label();
		a.mov_imm(16, start);
		a.sub(a64::zr, 11, 16, Shift::lsl, 0, true, true);
		a.b(Cond::cc, next);
		a.mov_imm(16, end);
		a.sub(a64::zr, 11, 16, Shift::lsl, 0, true, true);
		a.b(Cond::cc, is_native);
		a.bind(next);
	}
	// x64 code: the caller calls the exit thunk, which finds the target in x9.
	a.mov(9, 11);
	a.mov(11, 10);
	a.bind(is_native);
	a.ret();
	a.finish();
	return a.words;
}

std::vector<uint32_t> arm64ec_unsupported()
{
	Assembler a;
	a.brk(0xec);
	a.finish();
	return a.words;
}

std::vector<uint32_t> return_stub()
{
	Assembler a;
	a.mov_imm(s0, static_cast<uint32_t>(ExitReason::returned), false);
	a.ldr(address_register, state_register, state_offset::exit_trampoline, 8);
	a.br(address_register);
	a.finish();
	return a.words;
}

}

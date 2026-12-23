#include "string_compare.h"

#if RAVEN_GUEST_CORE
#include "cpu_state.h"
#else
#include "x86_decoder.h"
#endif

namespace raven::translate {

#if RAVEN_GUEST_CORE

// Runs operation on CpuState, where the caller put the XMM operands and takes the mask from; address is its memory operand's.
extern "C" __attribute__((preserve_most)) void raven_guest_string_compare(CpuState *cpu, StringCompare operation, uint64_t address)
{
	CpuState &state = *cpu;
	const Mnemonic mnemonic = operation.mnemonic;
	const unsigned control = operation.control;
	const uint64_t *const a = state.xmm[operation.first];
	uint64_t loaded[2];
	const uint64_t *b = loaded;
	if (operation.second == no_register) {
		// One register each, as x87.cpp's accesses: the compiler would make an ldp of them, whose faults have no valid syndrome.
		__asm__ volatile("ldr %0, [%1]" : "=r"(loaded[0]) : "r"(address) : "memory");
		__asm__ volatile("ldr %0, [%1]" : "=r"(loaded[1]) : "r"(address + 8) : "memory");
	} else
		b = state.xmm[operation.second];

	// imm8 bits 1:0: unsigned bytes, unsigned words, signed bytes, signed words.
	const bool words = control & 1, is_signed = control & 2;
	const unsigned count = words ? 8 : 16;
	auto element = [&](const uint64_t *from, unsigned i) -> int32_t {
		if (words) {
			const auto value = static_cast<uint16_t>(from[i / 4] >> 16 * (i % 4));
			return is_signed ? int16_t(value) : int32_t(value);
		}
		const auto value = static_cast<uint8_t>(from[i / 8] >> 8 * (i % 8));
		return is_signed ? int8_t(value) : int32_t(value);
	};
	// The lengths: explicit in EAX and EDX (RAX and RDX with REX.W), as absolute values saturated to the element count; implicit,
	// up to the first null element.
	const bool explicit_lengths = mnemonic == Mnemonic::pcmpestri || mnemonic == Mnemonic::pcmpestrm;
	auto length = [&](unsigned reg, const uint64_t *from) -> unsigned {
		if (explicit_lengths) {
			int64_t value = operation.wide_lengths ? int64_t(state.gpr[reg]) : int64_t(int32_t(state.gpr[reg]));
			const uint64_t magnitude = value < 0 ? uint64_t(0) - uint64_t(value) : uint64_t(value);
			return magnitude > count ? count : unsigned(magnitude);
		}
		unsigned i = 0;
		while (i < count && element(from, i) != 0)
			++i;
		return i;
	};
	const unsigned la = length(rax, a), lb = length(rdx, b);

	// imm8 bits 3:2: equal any, ranges, equal each, equal ordered. IntRes1 bit j is about element j of the second operand.
	const unsigned aggregation = control >> 2 & 3;
	uint32_t result = 0;
	for (unsigned j = 0; j < count; ++j) {
		bool bit = false;
		switch (aggregation) {
		case 0:
			for (unsigned i = 0; i < la && j < lb; ++i)
				bit |= element(a, i) == element(b, j);
			break;
		case 1:
			for (unsigned i = 0; i + 1 < count && i + 1 < la + 1 && j < lb; i += 2)
				if (i + 1 < la)
					bit |= element(b, j) >= element(a, i) && element(b, j) <= element(a, i + 1);
			break;
		case 2: {
			const bool valid_a = j < la, valid_b = j < lb;
			bit = valid_a && valid_b ? element(a, j) == element(b, j) : !valid_a && !valid_b;
			break;
		}
		default:
			bit = true;
			for (unsigned k = 0; k + j < count && bit; ++k) {
				const bool valid_a = k < la, valid_b = j + k < lb;
				if (!valid_a)
					break;
				bit = valid_b && element(a, k) == element(b, j + k);
			}
			break;
		}
		result |= uint32_t(bit) << j;
	}
	// imm8 bits 5:4: as is, negated, as is, negated only over the second operand's valid elements.
	const uint32_t all = (1u << count) - 1;
	switch (control >> 4 & 3) {
	case 1: result = ~result & all; break;
	case 3: result ^= (1u << lb) - 1; break;
	default: break;
	}

	if (mnemonic == Mnemonic::pcmpestri || mnemonic == Mnemonic::pcmpistri) {
		// imm8 bit 6: the lowest set bit, or the highest; the element count when none is set.
		unsigned index = count;
		if (result)
			index = (control & 0x40) ? 31u - unsigned(__builtin_clz(result)) : unsigned(__builtin_ctz(result));
		state.gpr[rcx] = index;
	} else {
		// imm8 bit 6: the bits, zero-extended, or each element all ones where its bit is set.
		uint64_t mask[2] = {result, 0};
		if (control & 0x40) {
			const unsigned size = words ? 16 : 8;
			mask[0] = 0;
			for (unsigned j = 0; j < count; ++j)
				if (result >> j & 1)
					mask[j * size / 64] |= ((1ull << size) - 1) << (j * size % 64);
		}
		state.xmm[0][0] = mask[0];
		state.xmm[0][1] = mask[1];
		if (operation.vex)
			state.ymm_high[0][0] = state.ymm_high[0][1] = 0;
	}
	// CF: any bit set; ZF: the second operand is shorter than the register; SF: the first is; OF: bit 0. AF and PF clear.
	const bool cf = result != 0, zf = lb < count, sf = la < count, of = result & 1;
	state.nzcv = (sf ? 1ull << 31 : 0) | (zf ? 1ull << 30 : 0) | (cf ? 0 : 1ull << 29) | (of ? 1ull << 28 : 0);
	state.parity_source = 1;
	state.adjust_source = 1;
}

#else

bool string_compare_supported(const Instruction &instruction)
{
	const Mnemonic mnemonic = instruction.mnemonic;
	return (mnemonic == Mnemonic::pcmpestri || mnemonic == Mnemonic::pcmpestrm || mnemonic == Mnemonic::pcmpistri ||
			   mnemonic == Mnemonic::pcmpistrm) &&
		(!instruction.vex || instruction.vector_size == 16);
}

StringCompare string_compare_operation(const Instruction &instruction)
{
	const Operand &second = instruction.operands[1];
	return {instruction.mnemonic, static_cast<uint8_t>(instruction.operands[2].value), instruction.operands[0].reg,
		second.kind == OperandKind::mem ? no_register : second.reg, instruction.operand_size == 8, instruction.vex};
}

#endif

}

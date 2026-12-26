#pragma once

#include "x86_mnemonic.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace raven::translate {

enum class Segment : uint8_t { none, es, cs, ss, ds, fs, gs };

struct Operand {
	OperandKind kind = OperandKind::none;
	// In bytes; 0 for the address of lea, which reads no memory.
	uint8_t size = 0;
	uint8_t reg = no_register;
	uint8_t base = no_register;
	uint8_t index = no_register;
	uint8_t scale = 1;
	bool rip_relative = false;
	// A SIB byte that names no index though ModRM alone could have said the same: LLVM prints its index as riz.
	bool redundant_sib = false;
	// A gather's index (VSIB): an XMM (16) or YMM (32) register, index its number; 0 for a general register.
	uint8_t vector_index = 0;
	Segment segment = Segment::none;
	// The size of an immediate as encoded, before any sign extension.
	uint8_t encoded_size = 0;
	// The displacement of a memory operand, the value of an immediate (sign-extended to the operand size) or the target of a branch.
	int64_t value = 0;
};

struct Instruction {
	Mnemonic mnemonic = Mnemonic::invalid;
	uint8_t length = 0;
	// The condition of jcc, setcc and cmovcc in x86 encoding order (o, no, b, ae, e, ne, be, a, s, ns, p, np, l, ge, le, g).
	uint8_t condition = 0;
	uint8_t operand_size = 4;
	uint8_t address_size = 8;
	bool lock = false;
	bool rep = false;
	bool repne = false;
	uint8_t count = 0;
	std::array<Operand, 4> operands{};
	// VEX-encoded: an SSE mnemonic names its VEX form (the operands then follow the VEX order: destination, the VEX.vvvv source, the
	// ModRM source, any immediate), and vector_size is 32 for a 256-bit form (VEX.L), 16 otherwise.
	bool vex = false;
	uint8_t vector_size = 16;
	// The opcode: one byte, or 0x0f00 | byte, 0x0f3800 | byte, 0x0f3a00 | byte for the escape maps.
	uint32_t opcode = 0;
};

// Decodes the 64-bit mode instruction at the start of bytes, which sits at address. Never reads past bytes.
Instruction decode(std::span<const uint8_t> bytes, uint64_t address);

// The instruction in the Intel syntax LLVM's disassembler prints, for the mnemonics with semantics; empty for the others.
std::string format_intel(const Instruction &instruction);

}

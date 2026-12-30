#pragma once

#include "x86_mnemonic.h"

namespace raven::translate {

struct Instruction;

// SSE4.2's string compares, pcmpestri, pcmpestrm, pcmpistri and pcmpistrm (and their VEX.128 forms), run in software in the guest core
// (guest_core.h), as x87 does. What the core is told of one: the registers of the operands, second being no_register when it is in
// memory, imm8, and whether the explicit lengths are RAX and RDX rather than EAX and EDX.
struct StringCompare {
	Mnemonic mnemonic = Mnemonic::invalid;
	uint8_t control = 0;
	uint8_t first = 0;
	uint8_t second = no_register;
	bool wide_lengths = false;
	bool vex = false;
	uint8_t unused = 0;
};
static_assert(sizeof(StringCompare) == 8, "one register");

bool string_compare_supported(const Instruction &instruction);
// instruction, which string_compare_supported accepts, without its memory operand's address.
StringCompare string_compare_operation(const Instruction &instruction);

}

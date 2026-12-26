#pragma once

#include "x86_mnemonic.h"

namespace raven::translate {

// An x87 instruction as the core takes it (x87.cpp), small enough for one register: translated code hands it over as a constant, with
// the memory operand's address apart. Only the first operand can be memory.
struct X87Operation {
	Mnemonic mnemonic = Mnemonic::invalid;
	uint8_t count = 0;
	OperandKind kind = OperandKind::none;
	uint8_t size = 0;
	uint8_t reg = no_register;
	OperandKind second_kind = OperandKind::none;
	uint8_t second_reg = no_register;
};
static_assert(sizeof(X87Operation) == 8, "one register");

enum class X87Result : uint8_t {
	done,
	// A waiting instruction found an unmasked exception pending (FSW.ES): x86 raises #MF before running it. Nothing changed.
	fault,
};

}

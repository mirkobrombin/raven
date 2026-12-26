#pragma once

#include "cpu_state.h"
#include "guest_memory.h"
#include "x86_decoder.h"
#include "x87_operation.h"

#include <cstdint>

namespace raven::translate {

// The x87 core: instructions run on CpuState::x87, in software. The arithmetic is done on integers with the 80-bit format's 64-bit
// significand and 15-bit exponent and every precision and rounding control, so results are those of an x86 CPU to the bit
// (docs/macos/x87.md has the measurements); no host floating point is used. Translated code calls it in the guest (guest_core.h). What
// is declared here is the runtime's own copy, for an instruction translated code leaves with ExitReason::x87.

// Whether the core runs instruction.
bool x87_supported(const Instruction &instruction);

// instruction, which x87_supported accepts, without its memory operand's address.
X87Operation x87_operation(const Instruction &instruction);

// Runs instruction, which x87_supported accepts, on state; next is the address of the instruction after it (RIP-relative operands).
// Memory operands are read and written through memory.
X87Result x87_execute(CpuState &state, GuestMemory &memory, const Instruction &instruction, uint64_t next);

#if RAVEN_X87_DOUBLES
// For measuring option (b) of docs/macos/x87.md only, in the separate build that defines RAVEN_X87_DOUBLES (x87_measure): add, sub,
// mul, div and sqrt round their operands to double and compute in the host's double arithmetic instead. Results are then not x86's.
extern bool x87_double_arithmetic;
#endif

}

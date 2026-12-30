#pragma once

#include "cpu_state.h"
#include "guest_memory.h"
#include "x86_decoder.h"

#include <cstdint>

namespace raven::translate {

// div and idiv in the host, for what translated code does not finish inline (translator.cpp's divide): it leaves with
// ExitReason::cpuid at the instruction and the runtime runs it here on CpuState. next is the address of the instruction after it.
// by_zero and overflow (a quotient that does not fit): x86 raises #DE; nothing has changed then.
enum class DivideResult { done, by_zero, overflow };
bool divide_supported(const Instruction &instruction);
DivideResult divide(CpuState &state, const GuestMemory &memory, const Instruction &instruction, uint64_t next);

}

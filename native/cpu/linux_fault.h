#pragma once

#include "processor_fault.h"

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>
#include <sys/user.h>

namespace raven {

// The processor's own account of an exception, which the kernel hands on in a signal frame but not through ptrace.
struct ProcessorTrap {
	uint64_t number = 0, error = 0;
};

// A stop of guest code at a signal the processor caused.
struct SignalledFault {
	int signal = 0;
	const siginfo_t &information;
	const user_regs_struct &registers;
	bool wide = true;
	std::optional<ProcessorTrap> trap;
	// Reads up to so many bytes of guest memory: fewer where the rest cannot be read.
	std::function<std::vector<uint8_t>(uint64_t address, size_t size)> read;
	// The XSAVE area of the thread, asked for by floating-point exceptions alone.
	std::function<std::vector<uint8_t>()> extended_state;
};

ProcessorFault linux_processor_fault(const SignalledFault &stop);

// The memory or register operand of an instruction with a ModRM byte, as far as a fault asks for it.
struct FaultingInstruction {
	// 0 for the one-byte opcodes, then 0F, 0F38 and 0F3A.
	uint8_t map = 0, opcode = 0;
	// The mandatory prefix: 0, 0x66, 0xf3 or 0xf2. A 0x66 beside a repeat prefix shows in narrow.
	uint8_t prefix = 0;
	bool rex = false, wide = false, narrow = false, vector = false;
	// The ModRM byte's reg and rm fields, extended by the prefixes, and the address of a memory operand.
	bool has_operand = false, in_memory = false;
	uint8_t reg = 0, rm = 0;
	uint64_t address = 0;
	uint8_t immediate = 0;
};
std::optional<FaultingInstruction> decode_faulting_instruction(std::span<const uint8_t> code, const user_regs_struct &registers, bool wide);

}

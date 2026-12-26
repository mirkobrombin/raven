#include "linux_fault.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace raven {

namespace {

constexpr size_t longest_instruction = 15;
constexpr uint64_t page_size = 4096;

struct CodeReader {
	std::span<const uint8_t> code;
	size_t at = 0;
	bool ended = false;

	uint8_t peek() const { return at < code.size() ? code[at] : 0; }
	uint8_t byte()
	{
		ended |= at >= code.size();
		return ended ? 0 : code[at++];
	}
	int64_t signed_word()
	{
		uint32_t value = 0;
		for (unsigned index = 0; index < 4; ++index)
			value |= uint32_t(byte()) << (index * 8);
		return int32_t(value);
	}
};

uint64_t general_register(const user_regs_struct &r, unsigned number)
{
	const std::array<uint64_t, 16> values{r.rax, r.rcx, r.rdx, r.rbx, r.rsp, r.rbp, r.rsi, r.rdi, r.r8, r.r9, r.r10, r.r11, r.r12, r.r13, r.r14, r.r15};
	return values[number & 15];
}

struct Prefixes {
	bool operand = false, address = false;
	uint8_t repeat = 0, rex = 0;
	uint64_t segment = 0;
};

Prefixes read_prefixes(CodeReader &reader, const user_regs_struct &registers, bool wide)
{
	Prefixes found;
	for (;; reader.byte())
		switch (const uint8_t next = reader.peek()) {
		case 0x66: found.operand = true; break;
		case 0x67: found.address = true; break;
		case 0xf2: case 0xf3: found.repeat = next; break;
		case 0x64: found.segment = registers.fs_base; break;
		case 0x65: found.segment = registers.gs_base; break;
		case 0x26: case 0x2e: case 0x36: case 0x3e: case 0xf0: break;
		default:
			if (wide && (next & 0xf0) == 0x40)
				found.rex = reader.byte();
			return found;
		}
}

// The VEX and EVEX prefixes, which name the opcode map and the mandatory prefix and carry the bits of REX inverted. In 32-bit code
// their first bytes are LES, LDS and BOUND unless the next byte would name a register.
bool read_vector_prefix(CodeReader &reader, FaultingInstruction &result, uint8_t &rex, bool wide)
{
	const uint8_t first = reader.peek();
	const uint8_t second = reader.at + 1 < reader.code.size() ? reader.code[reader.at + 1] : 0;
	if ((first != 0xc4 && first != 0xc5 && first != 0x62) || (!wide && (second & 0xc0) != 0xc0))
		return false;
	reader.byte();
	const uint8_t place = reader.byte();
	uint8_t last = place;
	result.map = 1;
	rex = uint8_t(~place >> 5 & 4);
	if (first != 0xc5) {
		result.map = place & (first == 0x62 ? 7 : 31);
		last = reader.byte();
		rex = uint8_t((~place >> 5 & 7) | (last >> 4 & 8));
		if (first == 0x62)
			reader.byte();
	}
	constexpr std::array<uint8_t, 4> prefixes{0, 0x66, 0xf3, 0xf2};
	result.prefix = prefixes[last & 3];
	return result.vector = true;
}

void read_operand(CodeReader &reader, FaultingInstruction &result, const user_regs_struct &registers, const Prefixes &prefixes, uint8_t rex, bool wide)
{
	const uint8_t form = reader.byte(), mode = form >> 6, low = form & 7;
	result.has_operand = true;
	result.reg = uint8_t((form >> 3 & 7) | (rex & 4) << 1);
	result.rm = uint8_t(low | (rex & 1) << 3);
	if (mode == 3)
		return;
	result.in_memory = true;
	uint64_t address = 0;
	bool relative = false, absolute = low == 5 && !mode;
	if (low == 4) {
		const uint8_t scaled = reader.byte();
		const unsigned index = (scaled >> 3 & 7) | (rex & 2) << 2;
		absolute = (scaled & 7) == 5 && !mode;
		if (!absolute)
			address = general_register(registers, (scaled & 7) | (rex & 1) << 3);
		if (index != 4)
			address += general_register(registers, index) << (scaled >> 6);
	} else if (absolute) {
		relative = wide;
	} else {
		address = general_register(registers, result.rm);
	}
	if (absolute || mode == 2)
		address += uint64_t(reader.signed_word());
	else if (mode == 1)
		address += uint64_t(int64_t(int8_t(reader.byte())));
	// The instructions whose operand a fault asks for end here, so the next one begins here too.
	if (relative)
		address += registers.rip + reader.at;
	if (!wide || prefixes.address)
		address = uint32_t(address);
	address += prefixes.segment;
	result.address = wide ? address : uint32_t(address);
}

// Whether a ModRM byte follows the opcode, for every instruction of the longer maps and those of the first a fault asks about.
bool takes_operand(const FaultingInstruction &instruction)
{
	const uint8_t opcode = instruction.opcode;
	if (instruction.map == 1)
		return !(opcode >= 0x05 && opcode <= 0x0b) && !(opcode >= 0x30 && opcode <= 0x37) && opcode != 0x77 && !(opcode >= 0x80 && opcode <= 0x8f) &&
			!(opcode >= 0xa0 && opcode <= 0xa2) && !(opcode >= 0xa8 && opcode <= 0xaa) && !(opcode >= 0xc8 && opcode <= 0xcf);
	constexpr std::array<uint8_t, 9> with_operand{0x88, 0x89, 0x8c, 0x8f, 0xc6, 0xc7, 0xf6, 0xf7, 0xff};
	return instruction.map || std::find(with_operand.begin(), with_operand.end(), opcode) != with_operand.end();
}

}

std::optional<FaultingInstruction> decode_faulting_instruction(std::span<const uint8_t> code, const user_regs_struct &registers, bool wide)
{
	CodeReader reader{code.first(std::min(code.size(), longest_instruction))};
	FaultingInstruction result;
	const Prefixes prefixes = read_prefixes(reader, registers, wide);
	uint8_t rex = prefixes.rex;
	result.prefix = prefixes.repeat ? prefixes.repeat : prefixes.operand ? 0x66 : 0;
	if (!read_vector_prefix(reader, result, rex, wide) && reader.peek() == 0x0f) {
		reader.byte();
		result.map = reader.peek() == 0x38 ? 2 : reader.peek() == 0x3a ? 3 : 1;
		if (result.map > 1)
			reader.byte();
	}
	result.rex = prefixes.rex;
	result.wide = rex & 8;
	result.narrow = prefixes.operand;
	result.opcode = reader.byte();
	if (takes_operand(result)) {
		// The 16-bit forms of addresses are left out.
		if (!wide && prefixes.address)
			return std::nullopt;
		read_operand(reader, result, registers, prefixes, rex, wide);
	} else if (result.opcode == 0xd4) {
		result.immediate = reader.byte();
	}
	return reader.ended ? std::nullopt : std::optional(result);
}

namespace {

// Whether the instruction stores at the address, for the instructions that only store there; one that also reads its operand faults
// on the read first where nothing is mapped.
bool stores(const FaultingInstruction &instruction, const user_regs_struct &registers, uint64_t address, bool wide)
{
	const auto cut = [wide](uint64_t value) { return wide ? value : uint32_t(value); };
	const uint8_t opcode = instruction.opcode;
	switch (instruction.map) {
	case 0:
		switch (opcode) {
		case 0x88: case 0x89: case 0x8c: case 0x8f: case 0xa2: case 0xa3: case 0xaa: case 0xab: case 0xc6: case 0xc7:
		case 0x68: case 0x6a: case 0x9c: case 0xc8: case 0xe8:
			return true;
		case 0xa4: case 0xa5:
			return address - cut(registers.rdi) < 8;
		case 0xff:
			return address < cut(registers.rsp) && address + 8 >= cut(registers.rsp);
		default:
			return opcode >= 0x50 && opcode <= 0x57;
		}
	case 1:
		switch (opcode) {
		case 0x11: case 0x13: case 0x17: case 0x29: case 0x2b: case 0x7f: case 0xc3: case 0xd6: case 0xe7:
			return true;
		case 0x7e:
			return instruction.prefix != 0xf3;
		default:
			return opcode >= 0x90 && opcode <= 0x9f;
		}
	case 2:
		return opcode == 0x2e || opcode == 0x2f || opcode == 0x8e || (opcode == 0xf1 && instruction.prefix != 0xf2);
	case 3:
		return (opcode >= 0x14 && opcode <= 0x17) || opcode == 0x19 || opcode == 0x1b || opcode == 0x1d || opcode == 0x39 || opcode == 0x3b;
	default:
		return false;
	}
}

FaultAccess access_of(const SignalledFault &stop, uint64_t address, bool mapped)
{
	if (stop.trap)
		return stop.trap->error & 16 ? FaultAccess::execute : stop.trap->error & 2 ? FaultAccess::write : FaultAccess::read;
	// Without the processor's account the instruction tells. One that crosses into a page it cannot run faults at that page's start.
	const uint64_t ip = stop.registers.rip;
	if (address == ip || (address > ip && address - ip < longest_instruction && address % page_size == 0))
		return FaultAccess::execute;
	if (mapped && !stop.read(address, 1).empty())
		return FaultAccess::write;
	const auto instruction = decode_faulting_instruction(stop.read(ip, longest_instruction), stop.registers, stop.wide);
	return instruction && stores(*instruction, stop.registers, address, stop.wide) ? FaultAccess::write : FaultAccess::read;
}

// The instructions user mode may not run, as the processor reports them with a general protection fault: port input and output, the
// interrupt flag, hlt, invd, wbinvd, the control and debug register moves and the model-specific registers.
bool privileged(const FaultingInstruction &instruction)
{
	const uint8_t opcode = instruction.opcode;
	if (!instruction.map)
		return (opcode >= 0x6c && opcode <= 0x6f) || (opcode >= 0xe4 && opcode <= 0xe7) || (opcode >= 0xec && opcode <= 0xef) || opcode == 0xf4 ||
			opcode == 0xfa || opcode == 0xfb;
	return instruction.map == 1 && !instruction.vector &&
		(opcode == 0x08 || opcode == 0x09 || opcode == 0x30 || opcode == 0x32 || (opcode >= 0x20 && opcode <= 0x23));
}

// The processor has one exception for a divisor of zero and for a quotient too large; the divisor tells them apart.
bool divides_by_zero(const SignalledFault &stop)
{
	const auto instruction = decode_faulting_instruction(stop.read(stop.registers.rip, longest_instruction), stop.registers, stop.wide);
	if (!instruction || instruction->map)
		return true;
	if (instruction->opcode == 0xd4)
		return !instruction->immediate;
	if (instruction->opcode != 0xf6 && instruction->opcode != 0xf7)
		return true;
	const size_t size = instruction->opcode == 0xf6 ? 1 : instruction->wide ? 8 : instruction->narrow ? 2 : 4;
	uint64_t divisor = 0;
	if (instruction->in_memory) {
		const auto bytes = stop.read(instruction->address, size);
		std::memcpy(&divisor, bytes.data(), std::min(bytes.size(), size));
	} else if (size == 1 && !instruction->rex && instruction->rm >= 4) {
		// AH, CH, DH and BH.
		divisor = general_register(stop.registers, instruction->rm - 4U) >> 8;
	} else {
		divisor = general_register(stop.registers, instruction->rm);
	}
	return !(size == 8 ? divisor : divisor & ((uint64_t(1) << (size * 8)) - 1));
}

void read_float_state(const SignalledFault &stop, ProcessorFault &fault)
{
	const auto state = stop.extended_state();
	if (state.size() < 28)
		return;
	std::memcpy(&fault.x87_control, state.data(), 2);
	std::memcpy(&fault.x87_status, state.data() + 2, 2);
	std::memcpy(&fault.mxcsr, state.data() + 24, 4);
}

// Which unit raised a floating-point exception the kernel gave no number for. When both have one unmasked, as an x87 one waits for the
// next instruction of its own while vector code runs, the instruction tells.
FaultKind float_kind(const SignalledFault &stop, const ProcessorFault &fault)
{
	const bool x87 = fault.x87_status & ~fault.x87_control & 0x3f, sse = fault.mxcsr & ~(fault.mxcsr >> 7) & 0x3f;
	if (x87 != sse)
		return x87 ? FaultKind::x87 : FaultKind::sse;
	const auto instruction = decode_faulting_instruction(stop.read(stop.registers.rip, longest_instruction), stop.registers, stop.wide);
	return instruction && instruction->map ? FaultKind::sse : FaultKind::x87;
}

FaultKind protection_kind(const SignalledFault &stop)
{
	const auto code = stop.read(stop.registers.rip, longest_instruction);
	if (code.size() >= 2 && code[0] == 0xcd && code[1] == 0x29)
		return FaultKind::fast_fail;
	const auto instruction = decode_faulting_instruction(code, stop.registers, stop.wide);
	return instruction && privileged(*instruction) ? FaultKind::privileged_instruction : FaultKind::protection;
}

}

ProcessorFault linux_processor_fault(const SignalledFault &stop)
{
	const int code = stop.information.si_code;
	ProcessorFault fault;
	fault.instruction = stop.registers.rip;
	switch (stop.signal) {
	case SIGSEGV:
		if (code == SI_KERNEL) {
			fault.kind = protection_kind(stop);
			fault.fast_fail_code = uint32_t(stop.registers.rcx);
			break;
		}
		fault.kind = FaultKind::page;
		fault.address = reinterpret_cast<uint64_t>(stop.information.si_addr);
		fault.mapped = code == SEGV_ACCERR;
		fault.access = access_of(stop, fault.address, fault.mapped);
		break;
	case SIGBUS:
		// The kernel reports a stack address that is not canonical as SIGBUS too.
		if (code == SI_KERNEL || code == BUS_ADRALN) {
			fault.kind = code == BUS_ADRALN ? FaultKind::misaligned : FaultKind::protection;
			break;
		}
		fault.kind = FaultKind::in_page;
		fault.address = reinterpret_cast<uint64_t>(stop.information.si_addr);
		fault.mapped = true;
		fault.access = access_of(stop, fault.address, false);
		break;
	case SIGFPE:
		if (code == FPE_INTDIV) {
			fault.kind = divides_by_zero(stop) ? FaultKind::divide_by_zero : FaultKind::divide_overflow;
			break;
		}
		read_float_state(stop, fault);
		if (stop.trap)
			fault.kind = stop.trap->number == 19 ? FaultKind::sse : FaultKind::x87;
		else
			fault.kind = float_kind(stop, fault);
		break;
	case SIGILL:
		fault.kind = FaultKind::illegal_instruction;
		break;
	case SIGTRAP:
		// A single step and a hardware breakpoint stop at the instruction about to run.
		if (code == TRAP_TRACE || code == TRAP_HWBKPT) {
			fault.kind = FaultKind::single_step;
			break;
		}
		// The processor goes on past an int3.
		fault.kind = FaultKind::breakpoint;
		if (const auto before = stop.read(fault.instruction - 1, 1); !before.empty() && before.front() == 0xcc)
			--fault.instruction;
		break;
	default:
		break;
	}
	return fault;
}

}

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


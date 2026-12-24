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


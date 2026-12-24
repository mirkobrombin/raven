#pragma once

// Runs of x87 instructions whose registers stay in host registers (BlockTranslator::x87_run), shared by the in-process test (x87_test)
// and the vCPU one (hvf_x87_test): random programs against the core the runtime has for itself (x87_execute), and which programs do
// without calls of the core in translated code.

#include "x87_check.h"

#include <algorithm>
#include <array>
#include <initializer_list>

namespace raven::translate::x87_oracle {

// The checks' buffer as the runtime's core reads and writes it.
class BufferMemory final : public GuestMemory {
public:
	BufferMemory(uint64_t address, uint8_t *host) : address(address), host(host) {}
	std::span<const uint8_t> code(uint64_t) const override { return {}; }
	bool is_native(uint64_t) const override { return false; }
	void write(uint64_t at, const void *from, size_t size) override { std::memcpy(host + (at - address), from, size); }
	void read(uint64_t at, void *into, size_t size) const override { std::memcpy(into, host + (at - address), size); }
	void watch_code(uint64_t, size_t, bool) override {}
	size_t watch_granule() const override { return 4096; }

private:
	uint64_t address;
	uint8_t *host;
};

// A program of a few x87 instructions, most of them those a run takes, and the state it starts from.
class RandomProgram {
public:
	RandomProgram(uint64_t seed, uint64_t buffer) : word(seed * 0x9e3779b97f4a7c15 + 1) { make(buffer); }

	CpuState state;
	uint8_t memory[256] = {};
	std::vector<uint8_t> code;
	// Where each x87 instruction starts, and whether the flags are written before and after them.
	std::vector<size_t> starts;
	bool adds_before = false, compares_after = false;
	// Every value is a normal number near 1 and the state one a run takes: only what the arithmetic makes can call the core.
	bool plain = false;

private:
	uint64_t word;
	uint8_t bases[2] = {}, index = 0;

	uint64_t next()
	{
		word ^= word << 13;
		word ^= word >> 7;
		return word ^= word << 17;
	}
	unsigned below(unsigned n) { return static_cast<unsigned>((next() >> 20) % n); }
	bool one_in(unsigned n) { return below(n) == 0; }
	void put(std::initializer_list<unsigned> bytes)
	{
		for (const unsigned byte : bytes)
			code.push_back(static_cast<uint8_t>(byte));
	}

	uint64_t significand()
	{
		constexpr uint64_t top = uint64_t(1) << 63;
		const uint64_t bits = next();
		switch (below(8)) {
		case 0: return top | bits;
		case 1: case 2: return top | (bits & ~uint64_t(0x7ff));
		case 3: return top | (bits & ~((uint64_t(1) << 40) - 1));
		// Few bits, a tie or one beside it at some precision, and all ones: they carry out of the top or cancel.
		case 4: return top | uint64_t(below(16)) << 59;
		case 5: return top | uint64_t(1) << below(63);
		case 6: return ~uint64_t(0) << below(64);
		default: return top | (uint64_t(1) << below(63)) + 1 - below(3);
		}
	}
	unsigned exponent()
	{
		if (!plain && one_in(40)) {
			// Of the format, of what a run goes on with, and of the narrow formats.
			constexpr unsigned edges[] = {0, 1, 0x7ffe, 0x7fff, 0x1fff, 0x2000, 0x2001, 0x5ffe, 0x5fff, 0x6000, 0x3c01, 0x3c02, 0x43fd, 0x43fe,
				0x3f81, 0x3f82, 0x407d, 0x407e};
			return edges[below(18)];
		}
		if (!plain && one_in(4))
			return 0x3fff - 70 + below(140);
		return 0x3fff - 2 + below(5);
	}
	void value(uint8_t *at, unsigned size)
	{
		const uint64_t sign = below(2);
		uint64_t bits = significand();
		const unsigned scale = exponent();
		if (size == 10) {
			if (!plain && one_in(60))
				bits &= ~(uint64_t(1) << 63);
			const uint16_t top = static_cast<uint16_t>(sign << 15 | scale);
			std::memcpy(at, &bits, 8);
			std::memcpy(at + 8, &top, 2);
		} else if (size == 8) {
			const uint64_t narrow = scale < 0x3c01 ? 0 : std::min(scale - 0x3c00, 0x7ffu);
			bits = sign << 63 | narrow << 52 | (bits << 1 >> 12);
			std::memcpy(at, &bits, 8);
		} else {
			const uint32_t narrow = scale < 0x3f81 ? 0 : std::min(scale - 0x3f80, 0xffu);
			const uint32_t all = static_cast<uint32_t>(sign << 31 | uint64_t(narrow) << 23 | (bits << 1 >> 41));
			std::memcpy(at, &all, 4);
		}
	}
	// opcode with a memory operand at buffer + offset, through one of the two base registers and at times the index.
	void operand(unsigned opcode, unsigned extension, unsigned offset)
	{
		const unsigned base = bases[below(2)];
		const unsigned from = static_cast<unsigned>(base == bases[0] ? 0x80 : 0x40);
		const bool indexed = one_in(3);
		const int displacement = static_cast<int>(offset) - static_cast<int>(from) - (indexed ? 24 : 0);
		const bool narrow = displacement >= -128 && displacement < 128;
		const unsigned prefix = 0x40 | (indexed ? unsigned(index >> 3) << 1 : 0u) | base >> 3, mode = narrow ? 0x40 : 0x80;
		if (indexed || (base & 7) == 4)
			put({prefix, opcode, mode | 4 | extension << 3, (indexed ? 0xc0u | (index & 7u) << 3 : 0x20u) | (base & 7)});
		else
			put({prefix, opcode, mode | extension << 3 | (base & 7)});
		for (unsigned i = 0; i < (narrow ? 1 : 4); ++i)
			put({static_cast<unsigned>(displacement >> 8 * i) & 0xff});
	}

	void make(uint64_t buffer)
	{
		plain = one_in(3);
		for (unsigned at = 0; at < 64; at += 16)
			value(memory + at, 10);
		for (unsigned at = 64; at < 112; at += 8)
			value(memory + at, 8);
		for (unsigned at = 112; at < 144; at += 4)
			value(memory + at, 4);
		for (uint64_t &reg : state.gpr)
			reg = next();
		// Any register but RSP can hold an address; RDI is for the flags.
		constexpr uint8_t usable[] = {rax, rcx, rdx, rbx, rbp, rsi, r8, r9, r10, r11, r12, r13, r14, r15};
		const unsigned from = below(14);
		bases[0] = usable[from];
		bases[1] = usable[(from + 1 + below(6)) % 14];
		index = usable[(from + 7 + below(6)) % 14];
		state.gpr[bases[0]] = buffer + 0x80;
		state.gpr[bases[1]] = buffer + 0x40;
		state.gpr[index] = 3;
		state.gpr[rdi] = uint64_t(1) << 63;
		state.nzcv = next() & 0xf0000000;
		state.parity_source = next() & 0xff;
		state.adjust_source = next() & 0xff;

		X87State &x87 = state.x87;
		constexpr uint16_t precisions[] = {0, 0x200, 0x300, 0x300, 0x200, 0x100};
		x87.fcw = static_cast<uint16_t>(0x7f | precisions[below(plain ? 5 : 6)]);
		if (!plain && one_in(12))
			x87.fcw |= static_cast<uint16_t>(0x400 << below(2));
		if (!plain && one_in(20))
			x87.fcw &= static_cast<uint16_t>(~(1u << below(6)));
		x87.load_status(static_cast<uint16_t>(next() & 0x7f7f));
		x87.summarize();
		unsigned depth = 2 + below(5);
		for (unsigned i = 0; i < depth; ++i)
			x87.ftw |= static_cast<uint8_t>(1u << ((x87.top + i) & 7));
		if (!plain && one_in(25))
			x87.ftw ^= static_cast<uint8_t>(1u << below(8));
		for (auto &reg : x87.st)
			value(reinterpret_cast<uint8_t *>(reg), 10);

		adds_before = one_in(2);
		if (adds_before)
			put({0x48, 0x01, 0xff});
		for (unsigned length = 1 + below(one_in(8) ? 40 : 12); length--;) {
			starts.push_back(code.size());
			depth = instruction(depth);
		}
		compares_after = one_in(3);
		if (compares_after)
			put({0x48, 0x39, 0xdb});
		put({0xc3});
	}
	unsigned instruction(unsigned depth)
	{
		// At times a register past the stack's end, or a push onto a full one.
		const bool wrong = !plain && one_in(60);
		const unsigned other = wrong ? below(8) : below(std::max(depth, 1u));
		const unsigned kind = below(plain ? 17 : 18);
		if (kind < 4 && (depth < 7 || wrong)) {
			switch (below(8)) {
			case 0: put({0xd9, 0xe8}); break;
			case 1: put({0xd9, plain ? 0xe8u : 0xeeu}); break;
			case 2: put({0xd9, 0xc0 | other}); break;
			case 3: case 4: operand(0xdb, 5, 16 * below(4)); break;
			case 5: operand(0xd9, 0, 112 + 4 * below(8)); break;
			default: operand(0xdd, 0, 64 + 8 * below(6)); break;
			}
			return std::min(depth + 1, 8u);
		}
		if (kind < 7) {
			switch (below(5)) {
			case 0: put({0xdd, 0xd0 | other}); return depth;
			case 1:
				if (depth < 3)
					break;
				put({0xdd, 0xd8 | other});
				return depth - 1;
			case 2: put({0xd9, 0xe0u | below(2)}); return depth;
			default: break;
			}
			put({0xd9, 0xc8 | other});
			return depth;
		}
		if (kind < 16) {
			// fadd, fmul, fsub and fsubr.
			constexpr unsigned extensions[] = {0, 1, 4, 5};
			const unsigned extension = extensions[below(4)];
			switch (below(5)) {
			case 0: operand(0xd8, extension, 112 + 4 * below(8)); return depth;
			case 1: operand(0xdc, extension, 64 + 8 * below(6)); return depth;
			case 2: put({0xd8, 0xc0 | extension << 3 | other}); return depth;
			case 3: put({0xdc, 0xc0 | extension << 3 | other}); return depth;
			default: break;
			}
			if (depth < 3) {
				put({0xd8, 0xc0 | extension << 3 | other});
				return depth;
			}
			put({0xde, 0xc0 | extension << 3 | std::max(other, 1u)});
			return depth - 1;
		}
		// Stores, which end a run (16), and what does not belong to one: fdiv, fsqrt, fcomi, fnstsw ax, fstp m64, fst m32, fstp m80, fild m32, fnstcw.
		switch (kind == 16 ? 4 + below(3) : below(9)) {
		case 0: put({0xd8, 0xf0 | other}); return depth;
		case 1: put({0xd9, 0xfa}); return depth;
		case 2: put({0xdb, 0xf0 | other}); return depth;
		case 3:
			// AX: only where no operand needs it.
			if (bases[0] != rax && bases[1] != rax && index != rax)
				put({0xdf, 0xe0});
			else
				put({0xd9, 0xc8});
			return depth;
		case 4: operand(0xdd, 3, 144 + 8 * below(8)); return std::max(depth, 1u) - 1;
		case 5:
			if (depth > 2 && one_in(2)) {
				operand(0xd9, 3, 144 + 4 * below(16));
				return depth - 1;
			}
			operand(one_in(2) ? 0xd9 : 0xdd, 2, 144 + 8 * below(8));
			return depth;
		case 6: operand(0xdb, 7, 144 + 16 * below(4)); return std::max(depth, 1u) - 1;
		case 7:
			if (depth > 6)
				break;
			operand(0xdb, 0, 144 + 4 * below(16));
			return depth + 1;
		default: break;
		}
		operand(0xd9, 7, 208 + 2 * below(8));
		return depth;
	}
};

// Which form a run takes, seen in whether it calls the core: the fast one for normal numbers whatever TOP and the precision, the other
// for what the fast one leaves to it. The results are the random programs' to check.
inline std::vector<std::string> check_run_forms(Runtime &runtime, CodeAllocator &cache,
	const std::function<uint64_t(const std::vector<uint8_t> &)> &add, uint64_t stack_top, uint64_t buffer, uint8_t *buffer_host)
{
	std::vector<std::string> problems;
	CpuState &state = runtime.state();
	const uint64_t gate = state.x87_gate, core = state.x87_core;
	const CountingEntry counting = counting_entry(cache, gate), direct = counting_entry(cache, core);
	state.x87_gate = counting.address;
	state.x87_core = direct.address;
	// At buffer: doubles; at buffer + 64: 2^0x1800 in 80 bits, then 2^-0x1800; at buffer + 128: more doubles.
	const double doubles[] = {3, 0.1, 5, 0.3, 0, 0x1p-1060, 0x1p-63, 0x1p-64};
	const double limits[] = {0x1p1022, 0x1p1023, 0x1p-1022, 0.25, 0x1p126, 0x1p127, 0x1p-126};
	// fld qword [r15]; fmul qword [r15 + 8]; fld qword [r15 + 16]; fmul qword [r15 + 24]; fxch st(1); faddp st(2); faddp st(1).
	const std::vector<uint8_t> products = {0x41, 0xdd, 0x07, 0x41, 0xdc, 0x4f, 8, 0x41, 0xdd, 0x47, 16, 0x41, 0xdc, 0x4f, 24, 0xd9, 0xc9, 0xde,
		0xc2, 0xde, 0xc1};
	struct Case {
		const char *name;
		std::vector<uint8_t> code;
		bool fast;
		uint16_t fcw = 0x27f;
		// Bit n: ST(n) is full, 1.5.
		uint8_t full = 1;
	};
	const std::vector<Case> cases = {
		{"two products and their sums, 53 bits", products, true},
		{"64 bits", products, true, 0x37f},
		{"24 bits", products, true, 0x07f},
		{"rounding down", products, false, 0x67f},
		{"rounding to zero", products, false, 0xe7f},
		{"PE unmasked", {0xd8, 0xc0}, false, 0x25f},
		{"DE unmasked", products, false, 0x27d},
		{"UE unmasked", products, false, 0x26f},
		{"an empty register", products, false, 0x27f, 0},
		{"a push onto a full one", products, false, 0x27f, 0x81},
		{"one below that", products, false, 0x27f, 0x41},
		{"one beyond", products, true, 0x27f, 0x21},
		{"fld st(7); faddp, all full", {0xd9, 0xc7, 0xde, 0xc1}, false, 0x27f, 0xff},
		{"one instruction: fadd st, st", {0xd8, 0xc0}, true},
		{"fmul by a double of zero", {0x41, 0xdc, 0x4f, 32}, false},
		{"fadd of a denormal double", {0x41, 0xdc, 0x47, 40}, false},
		{"63 bits apart: fld1; fadd qword [r15 + 48]", {0xd9, 0xe8, 0x41, 0xdc, 0x47, 48}, true},
		{"64 bits apart: fld1; fadd qword [r15 + 56]", {0xd9, 0xe8, 0x41, 0xdc, 0x47, 56}, false},
		{"fsub st, st", {0xd8, 0xe0}, false},
		{"fadd st, st; fstp qword [r15 + 96]", {0xd8, 0xc0, 0x41, 0xdd, 0x5f, 96}, true},
		{"fadd st, st; fst dword [r15 + 96]", {0xd8, 0xc0, 0x41, 0xd9, 0x57, 96}, true},
		{"fadd st, st; fstp tbyte [r15 + 96]", {0xd8, 0xc0, 0x41, 0xdb, 0x7f, 96}, true},
		// fmul qword [r15 + n]; fst qword or dword [r15 + 96], of 1.5 times a limit.
		{"1.5 * 2^1022 to a double", {0x41, 0xdc, 0x8f, 128, 0, 0, 0, 0x41, 0xdd, 0x57, 96}, true},
		{"1.5 * 2^1023 to a double", {0x41, 0xdc, 0x8f, 136, 0, 0, 0, 0x41, 0xdd, 0x57, 96}, false},
		{"1.5 * 2^-1022 to a double", {0x41, 0xdc, 0x8f, 144, 0, 0, 0, 0x41, 0xdd, 0x57, 96}, true},
		{"1.5 * 2^-1024 to a double", {0x41, 0xdc, 0x8f, 144, 0, 0, 0, 0x41, 0xdc, 0x8f, 152, 0, 0, 0, 0x41, 0xdd, 0x57, 96}, false},
		{"1.5 * 2^126 to a single", {0x41, 0xdc, 0x8f, 160, 0, 0, 0, 0x41, 0xd9, 0x57, 96}, true},
		{"1.5 * 2^127 to a single", {0x41, 0xdc, 0x8f, 168, 0, 0, 0, 0x41, 0xd9, 0x57, 96}, false},
		{"1.5 * 2^-126 to a single", {0x41, 0xdc, 0x8f, 176, 0, 0, 0, 0x41, 0xd9, 0x57, 96}, true},
		{"1.5 * 2^-128 to a single", {0x41, 0xdc, 0x8f, 176, 0, 0, 0, 0x41, 0xdc, 0x8f, 152, 0, 0, 0, 0x41, 0xd9, 0x57, 96}, false},
		{"2^0x1800 to a double: fld tbyte [r15 + 64]; fmulp; fstp qword [r15 + 96]", {0x41, 0xdb, 0x6f, 64, 0xde, 0xc9, 0x41, 0xdd, 0x5f, 96}, false},
		{"2^-0x1800 to a single: fld tbyte [r15 + 80]; fmulp; fstp dword [r15 + 96]", {0x41, 0xdb, 0x6f, 80, 0xde, 0xc9, 0x41, 0xd9, 0x5f, 96}, false},
		{"fldz; faddp", {0xd9, 0xee, 0xde, 0xc1}, false},
		{"2^0x1800, once: fld tbyte [r15 + 64]; fmulp", {0x41, 0xdb, 0x6f, 64, 0xde, 0xc9}, true},
		{"2^0x1800, squared: fld tbyte [r15 + 64]; fmul st, st", {0x41, 0xdb, 0x6f, 64, 0xd8, 0xc8}, false},
		{"2^-0x1800, squared: fld tbyte [r15 + 80]; fmul st, st", {0x41, 0xdb, 0x6f, 80, 0xd8, 0xc8}, false},
	};
	for (const Case &item : cases)
		for (unsigned top = 0; top < 8; ++top) {
			std::memset(buffer_host, 0, 256);
			std::memcpy(buffer_host, doubles, sizeof doubles);
			std::memcpy(buffer_host + 128, limits, sizeof limits);
			for (const auto &[at, exponent] : {std::pair<size_t, uint16_t>{64, 0x3fff + 0x1800}, {80, 0x3fff - 0x1800}}) {
				buffer_host[at + 7] = 0x80;
				std::memcpy(buffer_host + at + 8, &exponent, 2);
			}
			state.gpr[rsp] = stack_top;
			state.gpr[r15] = buffer;
			state.x87 = X87State{};
			state.x87.fcw = item.fcw;
			state.x87.load_status(static_cast<uint16_t>(top << 11));
			for (unsigned i = 0; i < 8; ++i)
				if (item.full >> i & 1) {
					const unsigned reg = (top + i) & 7;
					state.x87.ftw |= static_cast<uint8_t>(1u << reg);
					state.x87.st[reg][0] = 0xc000000000000000;
					state.x87.st[reg][1] = 0x3fff;
				}
			std::vector<uint8_t> code = item.code;
			code.push_back(0xc3);
			counting.calls = direct.calls = 0;
			const ExitReason reason = runtime.call(add(code)).reason;
			const uint64_t calls = counting.calls + direct.calls;
			if (reason != ExitReason::returned || (calls == 0) != item.fast)
				problems.push_back(std::string(item.name) + ", TOP " + std::to_string(top) + ": exit " +
					std::to_string(static_cast<unsigned>(reason)) + ", " + std::to_string(calls) + " calls of the x87 core");
		}
	state.x87_gate = gate;
	state.x87_core = core;
	return problems;
}

struct RunTotals {
	size_t programs = 0;
	// Those of plain values, and of these the ones that did not call the core.
	size_t plain = 0, without_core = 0;
};

// The programs of the seeds from first on: registers, flags, x87 state, memory and #MF as the runtime's core leaves them.
inline std::vector<std::string> check_random_runs(Runtime &runtime, CodeAllocator &cache,
	const std::function<uint64_t(const std::vector<uint8_t> &)> &add, uint64_t stack_top, uint64_t buffer, uint8_t *buffer_host,
	uint64_t first, size_t count, RunTotals &totals)
{
	std::vector<std::string> problems;
	CpuState &state = runtime.state();
	const uint64_t gate = state.x87_gate, core = state.x87_core;
	const CountingEntry counting = counting_entry(cache, gate), direct = counting_entry(cache, clobbering_entry(cache, core));
	state.x87_gate = counting.address;
	state.x87_core = direct.address;
	for (uint64_t seed = first; seed < first + count; ++seed) {
		RandomProgram program(seed, buffer);
		CpuState expected = program.state;
		expected.gpr[rsp] = stack_top;
		uint8_t memory[256];
		std::memcpy(memory, program.memory, sizeof memory);
		BufferMemory reference(buffer, memory);
		if (program.adds_before) {
			expected.gpr[rdi] = 0;
			expected.nzcv = 0x50000000;
			expected.parity_source = expected.adjust_source = 0;
		}
		size_t fault = 0;
		bool faults = false, only_runs = true;
		for (const size_t start : program.starts) {
			const Instruction instruction = decode(std::span(program.code).subspan(start), start);
			if (instruction.mnemonic == Mnemonic::invalid || !x87_supported(instruction)) {
				problems.push_back("seed " + std::to_string(seed) + ": the instruction at " + std::to_string(start) + " is not one for the core");
				break;
			}
			switch (instruction.mnemonic) {
			case Mnemonic::fdiv: case Mnemonic::fsqrt: case Mnemonic::fcomi: case Mnemonic::fild: only_runs = false; break;
			default: break;
			}
			if (x87_execute(expected, reference, instruction, 0) == X87Result::fault) {
				faults = true;
				fault = start;
				break;
			}
		}
		if (!faults && program.compares_after) {
			expected.nzcv = 0x60000000;
			expected.parity_source = expected.adjust_source = 0;
		}

		std::copy_n(program.state.gpr, 16, state.gpr);
		state.gpr[rsp] = stack_top;
		state.nzcv = program.state.nzcv;
		state.parity_source = program.state.parity_source;
		state.adjust_source = program.state.adjust_source;
		state.x87 = program.state.x87;
		std::memcpy(buffer_host, program.memory, sizeof program.memory);
		counting.calls = direct.calls = 0;
		const uint64_t address = add(program.code);
		const RunResult result = runtime.call(address);

		std::string problem;
		if (faults ? result.reason != ExitReason::fault || result.value != address + fault || state.exit_info != uint64_t(FaultKind::x87)
				   : result.reason != ExitReason::returned)
			problem = "exit " + std::to_string(static_cast<unsigned>(result.reason)) + (faults ? ", not #MF where the core has it" : "");
		for (unsigned reg = 0; reg < 16 && problem.empty(); ++reg)
			if (state.gpr[reg] != expected.gpr[reg] && !(faults && reg == rsp))
				problem = "register " + std::to_string(reg);
		if (problem.empty() && flags_of(state) != flags_of(expected))
			problem = "the flags";
		if (problem.empty() && std::memcmp(&state.x87, &expected.x87, 4) != 0)
			problem = "FCW or FSW";
		if (problem.empty() && std::memcmp(&state.x87, &expected.x87, sizeof expected.x87) != 0)
			problem = "the x87 registers, tags or TOP";
		if (problem.empty() && std::memcmp(buffer_host, memory, sizeof memory) != 0)
			problem = "memory";
		if (!problem.empty())
			problems.push_back("seed " + std::to_string(seed) + ": " + problem);
		++totals.programs;
		if (program.plain && only_runs) {
			++totals.plain;
			totals.without_core += counting.calls + direct.calls == 0;
		}
	}
	state.x87_gate = gate;
	state.x87_core = core;
	return problems;
}

// The line for the test's output, and a problem when hardly any program had its fast form taken: the comparison would say little then.
inline std::string describe(const RunTotals &totals, bool runs, std::vector<std::string> &problems)
{
	if (runs && totals.without_core * 10 < totals.plain * 6)
		problems.push_back("only " + std::to_string(totals.without_core) + " of " + std::to_string(totals.plain) +
			" random programs of plain values did without the core");
	return std::to_string(totals.programs) + " random programs, " + std::to_string(totals.plain) + " of plain values, " +
		std::to_string(totals.without_core) + " of them without the core";
}

}

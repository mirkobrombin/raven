#pragma once

// The x87 oracle's cases (x87.py, run on x86 by x87_oracle.c) and how the translator's run of one compares with x86's: shared by the
// in-process test (x87_test) and the vCPU one (hvf_x87_test). The build runs the oracle under Rosetta; testdata/x87_silicon.txt holds
// what an x86 CPU left where Rosetta disagrees with it, and replaces Rosetta's result there.

#include "a64_emitter.h"
#include "code_cache.h"
#include "cpu_state.h"
#include "runtime.h"
#include "x86_decoder.h"
#include "x87.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace raven::translate::x87_oracle {

struct Io {
	uint64_t registers[16];
	uint64_t flags;
	// In an output: the signal the case raised on x86, 0 when it returned.
	uint64_t signal;
	alignas(16) uint8_t fx[512];
	uint8_t buffer[256];
};
static_assert(offsetof(Io, fx) == 144 && offsetof(Io, buffer) == 656, "x87.py's run_case offsets");

struct Case {
	std::vector<uint8_t> code;
	std::string text;
	std::string family;
	Io input;
	Io output;
	bool silicon = false;
	size_t number = 0;
};

constexpr uint64_t CF = 1, PF = 4, AF = 16, ZF = 64, SF = 128, OF = 2048;
constexpr uint64_t all_flags = CF | PF | AF | ZF | SF | OF;

inline std::vector<Case> read_cases(const char *path)
{
	std::ifstream in(path, std::ios::binary);
	auto get = [&](void *to, size_t size) { in.read(static_cast<char *>(to), static_cast<std::streamsize>(size)); };
	auto get_string = [&](std::string &text) {
		uint32_t length = 0;
		get(&length, 4);
		text.resize(length);
		get(text.data(), length);
	};
	uint32_t count = 0;
	get(&count, 4);
	std::vector<Case> cases(in ? count : 0);
	for (Case &item : cases) {
		item.number = static_cast<size_t>(&item - cases.data());
		uint32_t length = 0;
		get(&length, 4);
		item.code.resize(length);
		get(item.code.data(), length);
		get_string(item.text);
		get_string(item.family);
		get(&item.input, sizeof(Io));
		get(&item.output, sizeof(Io));
	}
	if (!in)
		cases.clear();
	return cases;
}

// silicon_overrides.py's fingerprint of an output: FNV-1a 64 over the compared bytes, the others zeroed.
inline uint64_t fingerprint(const Case &item)
{
	Io io = item.output;
	io.registers[rsp] = io.registers[r15] = 0;
	io.flags &= 0x8d5;
	std::memset(io.fx + 6, 0, 18);
	for (unsigned i = 0; i < 8; ++i)
		std::memset(io.fx + 42 + 16 * i, 0, 6);
	std::memset(io.fx + 160, 0, sizeof io.fx - 160);
	static const std::regex image(R"((fnstenv|fnsave) \[r15(?: \+ (\d+))?\])");
	std::smatch match;
	if (std::regex_search(item.text, match, image)) {
		const size_t at = match[2].matched ? std::stoul(match[2]) : 0;
		std::memset(io.buffer + at + 12, 0, 14);
	}
	const auto *bytes = reinterpret_cast<const uint8_t *>(&io);
	uint64_t value = 0xcbf29ce484222325;
	for (size_t i = 0; i < sizeof io; ++i)
		value = (value ^ bytes[i]) * 0x100000001b3;
	return value;
}

// Applies the silicon results: one line per case, its number, its text, the fingerprint of Rosetta's result it was written against and
// field=hex pairs (docs/macos/x87-data/silicon_overrides.py says which). Returns how many cases changed, or -1 when a line does not
// match the cases or Rosetta's result for its case is no longer the one the line was written against (the file is then stale).
inline long apply_silicon(std::vector<Case> &cases, const char *path)
{
	std::ifstream in(path);
	if (!in)
		return -1;
	auto bytes_of = [](const std::string &hex) {
		std::vector<uint8_t> bytes;
		for (size_t i = 0; i + 1 < hex.size(); i += 2)
			bytes.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
		return bytes;
	};
	long changed = 0;
	std::string line;
	while (std::getline(in, line)) {
		if (line.empty() || line[0] == '#')
			continue;
		std::vector<std::string> parts;
		std::stringstream stream(line);
		for (std::string part; std::getline(stream, part, '\t');)
			parts.push_back(part);
		if (parts.size() < 3)
			return -1;
		const size_t number = std::stoul(parts[0]);
		if (number >= cases.size() || cases[number].text != parts[1])
			return -1;
		if (parts[2].rfind("rosetta=", 0) != 0 || std::stoull(parts[2].substr(8), nullptr, 16) != fingerprint(cases[number])) {
			std::fprintf(stderr, "case %zu (%s): Rosetta's result is not the one the silicon results were written against\n", number,
				parts[1].c_str());
			return -1;
		}
		Io &io = cases[number].output;
		for (size_t i = 3; i < parts.size(); ++i) {
			const size_t equals = parts[i].find('=');
			const std::string name = parts[i].substr(0, equals);
			const std::vector<uint8_t> value = bytes_of(parts[i].substr(equals + 1));
			uint8_t *to = nullptr;
			if (name[0] == 'r')
				to = reinterpret_cast<uint8_t *>(&io.registers[std::stoul(name.substr(1))]);
			else if (name == "flags")
				to = reinterpret_cast<uint8_t *>(&io.flags);
			else if (name == "signal")
				to = reinterpret_cast<uint8_t *>(&io.signal);
			else if (name == "fcw")
				to = io.fx;
			else if (name == "fsw")
				to = io.fx + 2;
			else if (name == "ftw")
				to = io.fx + 4;
			else if (name.rfind("st", 0) == 0)
				to = io.fx + 32 + 16 * std::stoul(name.substr(2));
			else if (name[0] == 'b')
				to = io.buffer + std::stoul(name.substr(1));
			if (!to)
				return -1;
			std::memcpy(to, value.data(), value.size());
		}
		cases[number].silicon = true;
		++changed;
	}
	return changed;
}

inline uint16_t word(const uint8_t *at)
{
	uint16_t value;
	std::memcpy(&value, at, 2);
	return value;
}

// A case's registers, flags and x87 state into state, in the form the runtime keeps between runs. The image holds ST(0)-ST(7);
// CpuState holds the physical registers, ST(i) being R((TOP + i) mod 8). RSP and R15 are the caller's: the stack and the buffer.
inline void load(CpuState &state, const Io &input)
{
	std::memcpy(state.gpr, input.registers, sizeof state.gpr);
	const uint64_t flags = input.flags;
	state.nzcv = ((flags & SF) ? 1ull << 31 : 0) | ((flags & ZF) ? 1ull << 30 : 0) | ((flags & CF) ? 0 : 1ull << 29) |
		((flags & OF) ? 1ull << 28 : 0);
	state.parity_source = (flags & PF) ? 0 : 1;
	state.adjust_source = ((flags & AF) ? 16 : 0) ^ state.parity_source;
	X87State &x87 = state.x87;
	x87 = X87State{};
	x87.fcw = word(input.fx);
	x87.fsw = word(input.fx + 2);
	x87.ftw = input.fx[4];
	const unsigned top = x87.top = x87.fsw >> 11 & 7;
	for (unsigned i = 0; i < 8; ++i)
		std::memcpy(x87.st[(top + i) & 7], input.fx + 32 + 16 * i, 10);
	std::memcpy(&state.mxcsr, input.fx + 24, 4);
}

inline uint64_t flags_of(const CpuState &state)
{
	uint64_t flags = 0;
	flags |= (state.nzcv >> 31 & 1) ? SF : 0;
	flags |= (state.nzcv >> 30 & 1) ? ZF : 0;
	flags |= (state.nzcv >> 29 & 1) ? 0 : CF;
	flags |= (state.nzcv >> 28 & 1) ? OF : 0;
	flags |= __builtin_popcount(static_cast<unsigned>(state.parity_source & 0xff)) % 2 == 0 ? PF : 0;
	flags |= ((state.parity_source ^ state.adjust_source) & 16) ? AF : 0;
	return flags;
}

inline std::string hex80(const uint8_t *value)
{
	char text[32];
	std::snprintf(text, sizeof text, "%02x%02x:%02x%02x%02x%02x%02x%02x%02x%02x", value[9], value[8], value[7], value[6], value[5],
		value[4], value[3], value[2], value[1], value[0]);
	return text;
}

// What the translator's run left that differs from x86's, or nothing: every general register but RSP and R15, the flags, FCW, FSW,
// the tags, all eight registers (80 bits, empty ones too), MXCSR and the buffer. The instruction and data pointers and the opcode
// are not compared, here or in an image fnstenv or fnsave stored: x86 CPUs differ in what they keep there.
inline std::string compare(const Case &item, const CpuState &state, const uint8_t *buffer)
{
	char text[200];
	const Io &x86 = item.output;
	for (unsigned r = 0; r < 16; ++r) {
		if (r == rsp || r == r15 || state.gpr[r] == x86.registers[r])
			continue;
		std::snprintf(text, sizeof text, "register %u is %#llx, x86 left %#llx", r, static_cast<unsigned long long>(state.gpr[r]),
			static_cast<unsigned long long>(x86.registers[r]));
		return text;
	}
	if (flags_of(state) != (x86.flags & all_flags)) {
		std::snprintf(text, sizeof text, "flags %#llx, x86 left %#llx", static_cast<unsigned long long>(flags_of(state)),
			static_cast<unsigned long long>(x86.flags & all_flags));
		return text;
	}
	const X87State &x87 = state.x87;
	if (x87.fcw != word(x86.fx) || x87.fsw != word(x86.fx + 2) || x87.ftw != x86.fx[4]) {
		std::snprintf(text, sizeof text, "fcw %#x fsw %#x ftw %#x, x86 left %#x %#x %#x", x87.fcw, x87.fsw, x87.ftw, word(x86.fx),
			word(x86.fx + 2), x86.fx[4]);
		return text;
	}
	const unsigned top = x87.fsw >> 11 & 7;
	if (x87.top != top) {
		std::snprintf(text, sizeof text, "top is %u, TOP in FSW %u", x87.top, top);
		return text;
	}
	for (unsigned i = 0; i < 8; ++i) {
		const uint8_t *mine = reinterpret_cast<const uint8_t *>(x87.st[(top + i) & 7]);
		if (std::memcmp(mine, x86.fx + 32 + 16 * i, 10) == 0)
			continue;
		std::snprintf(text, sizeof text, "st(%u) is %s, x86 left %s", i, hex80(mine).c_str(), hex80(x86.fx + 32 + 16 * i).c_str());
		return text;
	}
	uint32_t mxcsr;
	std::memcpy(&mxcsr, x86.fx + 24, 4);
	if (state.mxcsr != mxcsr) {
		std::snprintf(text, sizeof text, "mxcsr %#x, x86 left %#x", state.mxcsr, mxcsr);
		return text;
	}
	// fnstenv and fnsave: bytes 12-25 of the image are the pointers, the code selector and the opcode.
	unsigned skip_from = sizeof x86.buffer, skip_to = 0;
	static const std::regex image(R"((fnstenv|fnsave) \[r15(?: \+ (\d+))?\])");
	std::smatch match;
	if (std::regex_search(item.text, match, image)) {
		skip_from = (match[2].matched ? static_cast<unsigned>(std::stoul(match[2])) : 0) + 12;
		skip_to = skip_from + 14;
	}
	for (unsigned b = 0; b < sizeof x86.buffer; ++b)
		if (buffer[b] != x86.buffer[b] && !(b >= skip_from && b < skip_to)) {
			std::snprintf(text, sizeof text, "buffer byte %u is %#x, x86 left %#x", b, buffer[b], x86.buffer[b]);
			return text;
		}
	return {};
}

// Whether the core runs every instruction of the case; the others (the transcendental instructions, docs/macos/x87.md) are counted
// as not run rather than failed.
inline bool runs(const Case &item)
{
	size_t at = 0;
	while (at < item.code.size()) {
		const Instruction instruction = decode(std::span(item.code).subspan(at), at);
		if (instruction.mnemonic >= x87_first && instruction.mnemonic <= x87_last && !x87_supported(instruction))
			return false;
		if (instruction.mnemonic == Mnemonic::invalid)
			return true;
		at += instruction.length;
	}
	return true;
}

// Failures by family, and the first few of each in full.
struct Report {
	std::map<std::string, std::pair<size_t, size_t>> families;
	size_t failures = 0;
	size_t silicon = 0;
	std::map<std::string, size_t> not_run;
	void add(const Case &item, const std::string &problem)
	{
		auto &[cases, failed] = families[item.family];
		++cases;
		silicon += item.silicon;
		if (problem.empty())
			return;
		++failed;
		++failures;
		if (failed <= 12)
			std::fprintf(stderr, "%s: #%zu %s: %s\n", item.family.c_str(), item.number, item.text.c_str(), problem.c_str());
	}
	size_t skipped = 0;
	void skip(const Case &item)
	{
		++not_run[item.family];
		++skipped;
	}
	void print(const char *where) const
	{
		for (const auto &[family, counts] : families)
			std::printf("%s, %s: %zu cases, %zu failures\n", where, family.c_str(), counts.first, counts.second);
		for (const auto &[family, count] : not_run)
			std::printf("%s, %s: %zu cases not run, their instructions are not implemented\n", where, family.c_str(), count);
		std::printf("%s: %zu cases held to the x86 CPU's result where Rosetta differs\n", where, silicon);
	}
};

// What the cases cannot tell: they pass as well when every x87 instruction leaves translated code. add places x64 code and returns its
// address; buffer is the guest address of 256 bytes this process sees at buffer_host. Returns what went wrong.
inline std::vector<std::string> check_in_guest(Runtime &runtime, const std::function<uint64_t(const std::vector<uint8_t> &)> &add,
	uint64_t stack_top, uint64_t buffer, uint8_t *buffer_host)
{
	std::vector<std::string> problems;
	CpuState &state = runtime.state();
	auto prepare = [&] {
		for (unsigned r = 0; r < 16; ++r)
			state.gpr[r] = 0x1111111111111111 * r + 0x0123456789abcdef;
		state.gpr[rax] = 1;
		state.gpr[rbx] = 2;
		state.gpr[rsp] = stack_top;
		state.gpr[r15] = buffer;
		for (unsigned r = 0; r < 16; ++r)
			for (unsigned half = 0; half < 2; ++half) {
				state.xmm[r][half] = 0xa5a5000000000000 + 256 * r + half;
				state.ymm_high[r][half] = 0x5a5a000000000000 + 256 * r + half;
			}
		// ZF and OF, which no compare below leaves.
		state.nzcv = 1ull << 30 | 1ull << 29 | 1ull << 28;
		state.parity_source = state.adjust_source = 1;
		state.x87 = X87State{};
		state.mxcsr = 0x1f80;
		std::memset(buffer_host, 0, 256);
	};
	auto stored = [&](size_t offset) {
		uint64_t value;
		std::memcpy(&value, buffer_host + offset, 8);
		return value;
	};
	auto number = [](uint64_t value) {
		char text[24];
		std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(value));
		return std::string(text);
	};
	// What cmp rax, rbx leaves for 1 and 2.
	constexpr uint64_t compared = CF | PF | AF | SF;

	// fldz; mov ecx, 1000; again: fld1; faddp; dec ecx; jnz again; fstp qword [r15]; ret
	prepare();
	const uint64_t loop = add({0xd9, 0xee, 0xb9, 0xe8, 0x03, 0x00, 0x00, 0xd9, 0xe8, 0xde, 0xc1, 0xff, 0xc9, 0x75, 0xf8, 0x41, 0xdd, 0x1f,
		0xc3});
	const uint64_t runs = runtime.stats().runs;
	RunResult result = runtime.call(loop);
	const uint64_t entered = runtime.stats().runs - runs;
	if (result.reason != ExitReason::returned || stored(0) != 0x408f400000000000)
		problems.push_back("a loop of 1000 additions gave exit " + std::to_string(static_cast<unsigned>(result.reason)) + ", " +
			number(stored(0)));
	if (entered > 10)
		problems.push_back("a loop of 1000 x87 additions entered translated code " + std::to_string(entered) + " times");

	// cmp rax, rbx; fld qword [r15]; fld qword [rip + two]; fmul qword [rip + two]; faddp; pushfq; pop qword [r15 + 16];
	// fstp qword [r15 + 8]; ret; two: dq 2.0
	prepare();
	const uint64_t one_and_a_half = 0x3ff8000000000000;
	std::memcpy(buffer_host, &one_and_a_half, 8);
	const uint64_t live = add({0x48, 0x39, 0xd8, 0x41, 0xdd, 0x07, 0xdd, 0x05, 0x12, 0x00, 0x00, 0x00, 0xdc, 0x0d, 0x0c, 0x00, 0x00, 0x00,
		0xde, 0xc1, 0x9c, 0x41, 0x8f, 0x47, 0x10, 0x41, 0xdd, 0x5f, 0x08, 0xc3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40});
	CpuState before = state;
	result = runtime.call(live);
	if (result.reason != ExitReason::returned || stored(8) != 0x4016000000000000)
		problems.push_back("1.5 + 2 * 2 gave exit " + std::to_string(static_cast<unsigned>(result.reason)) + ", " + number(stored(8)));
	if ((stored(16) & all_flags) != compared)
		problems.push_back("the flags after x87 instructions are " + number(stored(16) & all_flags) + ", cmp left " + number(compared));
	for (unsigned r = 0; r < 16; ++r)
		if (state.gpr[r] != before.gpr[r])
			problems.push_back("x87 instructions changed general register " + std::to_string(r) + " to " + number(state.gpr[r]));
	if (std::memcmp(state.xmm, before.xmm, sizeof state.xmm) != 0 || std::memcmp(state.ymm_high, before.ymm_high, sizeof state.ymm_high) != 0)
		problems.push_back("x87 instructions changed an XMM or YMM register");
	if (state.mxcsr != before.mxcsr)
		problems.push_back("x87 instructions changed MXCSR to " + number(state.mxcsr));

	// add rcx, rcx, which leaves CF set, then fcmovb: fld1; fldz; add rcx, rcx; fcmovb st, st(1); fstp qword [r15]; and fcomi of 0 and 1
	// after an add without a carry: fldz; add rax, rbx; fcomi st, st(1); setb dl; ret
	prepare();
	state.gpr[rcx] = 1ull << 63;
	const uint64_t carries = add({0xd9, 0xe8, 0xd9, 0xee, 0x48, 0x01, 0xc9, 0xda, 0xc1, 0x41, 0xdd, 0x1f, 0xd9, 0xee, 0x48, 0x01, 0xd8, 0xdb,
		0xf1, 0x0f, 0x92, 0xc2, 0xc3});
	result = runtime.call(carries);
	if (result.reason != ExitReason::returned || stored(0) != 0x3ff0000000000000)
		problems.push_back("fcmovb after an add that carries gave " + number(stored(0)));
	if ((state.gpr[rdx] & 0xff) != 1)
		problems.push_back("setb after fcomi of 0 and 1 gave " + number(state.gpr[rdx] & 0xff));

	// One constant loaded on both sides of each instruction, whose address the block computes once: fld qword [rip + k]; OP;
	// fld qword [rip + k]; fstp qword [r15]; ret; k: dq 2.0
	const std::vector<std::pair<const char *, std::vector<uint8_t>>> between = {{"fadd", {0xd8, 0xc0}}, {"fmul", {0xd8, 0xc8}},
		{"fdiv", {0xd8, 0xf0}}, {"fsqrt", {0xd9, 0xfa}}, {"frndint", {0xd9, 0xfc}}, {"fxtract", {0xd9, 0xf4}}, {"fxam", {0xd9, 0xe5}},
		{"fcom", {0xd8, 0xd0}}, {"fldpi", {0xd9, 0xeb}}, {"fistp", {0x41, 0xdf, 0x7f, 0x20}}, {"fstp", {0x41, 0xdb, 0x7f, 0x20}},
		{"fnstenv", {0x41, 0xd9, 0x77, 0x20}}, {"fild", {0x41, 0xdf, 0x6f, 0x20}}};
	for (const auto &[name, op] : between) {
		prepare();
		std::vector<uint8_t> code = {0xdd, 0x05, static_cast<uint8_t>(op.size() + 10), 0, 0, 0};
		code.insert(code.end(), op.begin(), op.end());
		const uint8_t rest[] = {0xdd, 0x05, 4, 0, 0, 0, 0x41, 0xdd, 0x1f, 0xc3, 0, 0, 0, 0, 0, 0, 0, 0x40};
		code.insert(code.end(), rest, rest + sizeof rest);
		result = runtime.call(add(code));
		if (result.reason != ExitReason::returned || stored(0) != 0x4000000000000000)
			problems.push_back(std::string("a RIP-relative load after ") + name + " gave " + number(stored(0)));
	}

	// cmp rax, rbx; fld1; cmp rbx, rbx; ret, with an unmasked invalid operation pending: #MF at fld1, with the flags of the first cmp.
	prepare();
	state.x87.fcw = 0x37e;
	state.x87.fsw = 0x8081;
	before = state;
	const uint64_t pending = add({0x48, 0x39, 0xd8, 0xd9, 0xe8, 0x48, 0x39, 0xdb, 0xc3});
	result = runtime.call(pending);
	if (result.reason != ExitReason::fault || result.value != pending + 3 || state.exit_info != uint64_t(FaultKind::x87))
		problems.push_back("a pending exception gave exit " + std::to_string(static_cast<unsigned>(result.reason)) + " at " +
			number(result.value - pending) + ", exit_info " + number(state.exit_info));
	if (flags_of(state) != compared)
		problems.push_back("the flags at #MF are " + number(flags_of(state)) + ", cmp left " + number(compared));
	if (std::memcmp(&state.x87, &before.x87, sizeof state.x87) != 0)
		problems.push_back("#MF changed the x87 state");

	// add rcx, rcx, which carries and leaves CF in the other form; fld1 or fadd; ret: the same #MF with CF, PF and ZF.
	for (const auto &[name, op] : {std::pair<const char *, uint8_t>{"fld1", 0xd9}, {"fadd", 0xd8}}) {
		prepare();
		state.gpr[rcx] = 1ull << 63;
		state.x87.fcw = 0x37e;
		state.x87.fsw = 0x8081;
		result = runtime.call(add({0x48, 0x01, 0xc9, op, static_cast<uint8_t>(op == 0xd9 ? 0xe8 : 0xc0), 0x48, 0x39, 0xdb, 0xc3}));
		if (result.reason != ExitReason::fault || (flags_of(state) & (CF | PF | ZF | SF)) != (CF | PF | ZF))
			problems.push_back(std::string("the flags at ") + name + "'s #MF after an add that carries are " + number(flags_of(state)));
	}
	return problems;
}

// Where rounding turns: exact ties, what lies beyond the first 64 bits below them, and the widest and narrowest gaps between operands,
// worked out by hand from the exact results; and operands beside a normal one that are not normal. ST(0) op ST(1), or op a single after
// the code, to nearest, every exception masked.
inline std::vector<std::string> check_rounding(Runtime &runtime, const std::function<uint64_t(const std::vector<uint8_t> &)> &add,
	uint64_t stack_top)
{
	struct Case {
		const char *name;
		// The ModRM byte after 0xd8.
		uint8_t op;
		uint16_t fcw;
		uint64_t a;
		uint16_t a_exponent;
		uint64_t b;
		uint16_t b_exponent;
		uint64_t result;
		uint16_t result_exponent;
		uint16_t flags;
	};
	constexpr uint8_t fadd = 0xc1, fmul = 0xc9, fsub = 0xe1, fmul_single = 0x0d;
	constexpr uint16_t pc24 = 0x07f, pc53 = 0x27f, pc64 = 0x37f, DE = 2, OE = 8, PE = 0x20, C1 = 0x200;
	constexpr uint64_t one = uint64_t(1) << 63;
	const Case cases[] = {
		{"64 bits, tie, odd", fadd, pc64, one, 0x3fff, one | one >> 1, 0x3fc0, one | 2, 0x3fff, PE | C1},
		{"64 bits, tie, even", fadd, pc64, one | 1, 0x3fff, one | one >> 1, 0x3fc0, one | 2, 0x3fff, PE},
		{"64 bits, exact", fadd, pc64, one, 0x3fff, one, 0x3fc0, one | 1, 0x3fff, 0},
		{"64 bits, tie after a carry, even", fadd, pc64, one, 0x3fff, one | 1, 0x3fff, one, 0x4000, PE},
		{"64 bits, tie after a carry, odd", fadd, pc64, one | 2, 0x3fff, one | 1, 0x3fff, one | 2, 0x4000, PE | C1},
		{"64 bits, tie one further away, even", fadd, pc64, one, 0x3fff, one, 0x3fbf, one, 0x3fff, PE},
		{"64 bits, below a tie by the last bit of an operand 65 away", fsub, pc64, one, 0x3fff, one | 1, 0x3fbe, ~uint64_t(0), 0x3ffe, PE},
		{"64 bits, tie 65 away, odd", fsub, pc64, one, 0x3fff, one, 0x3fbe, one, 0x3fff, PE | C1},
		{"53 bits, tie, even", fmul, pc53, one | 0x400, 0x3fff, one, 0x3fff, one, 0x3fff, PE},
		{"53 bits, tie, odd", fmul, pc53, one | 0xc00, 0x3fff, one, 0x3fff, one | 0x1000, 0x3fff, PE | C1},
		{"53 bits, above a tie by bits past 64", fadd, pc53, one | 0x3ff, 0x3fff, one | 1, 0x3fc0, one | 0x800, 0x3fff, PE | C1},
		{"53 bits, inexact past 64 bits alone", fmul, pc53, one | 0x800, 0x3fff, one | 0x800, 0x3fff, one | 0x1000, 0x3fff, PE},
		{"53 bits, rounded up to the next power of two", fmul, pc53, ~uint64_t(0), 0x3fff, one, 0x3fff, one, 0x4000, PE | C1},
		{"24 bits, tie, even", fmul, pc24, one | uint64_t(1) << 39, 0x3fff, one, 0x3fff, one, 0x3fff, PE},
		{"24 bits, tie, odd", fmul, pc24, one | uint64_t(3) << 39, 0x3fff, one, 0x3fff, one | uint64_t(1) << 41, 0x3fff, PE | C1},
		{"the largest power of two, doubled", fmul, pc64, one, 0x7ffe, one, 0x4000, one, 0x7fff, OE | PE | C1},
		{"half of an infinity in ST(1)", fmul, pc64, one, 0x3ffe, one, 0x7fff, one, 0x7fff, 0},
		{"a multiple of a pseudo-denormal in ST(1)", fmul, pc64, one, 0x7000, one, 0, one, 0x3002, DE},
		{"a single infinity", fmul_single, pc64, one, 0x3fff, one, 0x3fff, one, 0x7fff, 0},
	};
	auto number = [](uint64_t value) {
		char text[24];
		std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(value));
		return std::string(text);
	};
	std::vector<std::string> problems;
	CpuState &state = runtime.state();
	for (const Case &item : cases) {
		state.gpr[rsp] = stack_top;
		state.x87 = X87State{};
		state.x87.fcw = item.fcw;
		state.x87.fsw = 6 << 11;
		state.x87.top = 6;
		state.x87.ftw = 0xc0;
		state.x87.st[6][0] = item.a;
		state.x87.st[6][1] = item.a_exponent;
		state.x87.st[7][0] = item.b;
		state.x87.st[7][1] = item.b_exponent;
		const ExitReason reason = runtime.call(add(item.op == fmul_single ?
			std::vector<uint8_t>{0xd8, item.op, 1, 0, 0, 0, 0xc3, 0, 0, 0x80, 0x7f} :
			std::vector<uint8_t>{0xd8, item.op, 0xc3})).reason;
		const uint64_t *const result = state.x87.st[6];
		if (reason != ExitReason::returned || result[0] != item.result || static_cast<uint16_t>(result[1]) != item.result_exponent ||
			state.x87.fsw != (6 << 11 | item.flags))
			problems.push_back(std::string("rounding, ") + item.name + ": " + number(result[0]) + " exponent " + number(result[1] & 0xffff) +
				" fsw " + number(state.x87.fsw));
	}
	return problems;
}

// TOP is in X87State twice, and instructions take it from top, not from FSW, which they get only when the one before has rounded
// (cpu_state.h). While the two agree nothing shows which one an instruction read: here FSW's says 3 and top 6. Each instruction must leave
// the registers, tags, top and memory it leaves when both say 6.
inline std::vector<std::string> check_top(Runtime &runtime, const std::function<uint64_t(const std::vector<uint8_t> &)> &add,
	uint64_t stack_top, uint64_t buffer, uint8_t *buffer_host)
{
	struct Case {
		const char *name;
		std::vector<uint8_t> code;
	};
	const Case cases[] = {
		{"fld m32", {0x41, 0xd9, 0x47, 0x10}}, {"fld m64", {0x41, 0xdd, 0x07}}, {"fld m80", {0x41, 0xdb, 0x6f, 0x20}},
		{"fld m64 of zero", {0x41, 0xdd, 0x47, 0x18}}, {"fld st(0)", {0xd9, 0xc0}}, {"fld st(1)", {0xd9, 0xc1}}, {"fld1", {0xd9, 0xe8}},
		{"fldz", {0xd9, 0xee}}, {"fldpi", {0xd9, 0xeb}}, {"fild m32", {0x41, 0xdb, 0x47, 0x30}}, {"fxch st(1)", {0xd9, 0xc9}},
		{"fst st(2)", {0xdd, 0xd2}}, {"fstp st(0)", {0xdd, 0xd8}}, {"fstp st(1)", {0xdd, 0xd9}}, {"fst m64", {0x41, 0xdd, 0x57, 0x40}},
		{"fstp m32", {0x41, 0xd9, 0x5f, 0x40}}, {"fstp m80", {0x41, 0xdb, 0x7f, 0x40}}, {"fistp m32", {0x41, 0xdb, 0x5f, 0x40}},
		{"fadd st, st(1)", {0xd8, 0xc1}}, {"fadd st(1), st", {0xdc, 0xc1}}, {"faddp", {0xde, 0xc1}}, {"fadd m32", {0x41, 0xd8, 0x47, 0x10}},
		{"fsub m64", {0x41, 0xdc, 0x27}}, {"fmul st, st(1)", {0xd8, 0xc9}}, {"fmulp", {0xde, 0xc9}}, {"fdiv st, st(1)", {0xd8, 0xf1}},
		{"fdivp", {0xde, 0xf9}}, {"fiadd m32", {0x41, 0xda, 0x47, 0x30}}, {"fsqrt", {0xd9, 0xfa}}, {"fchs", {0xd9, 0xe0}},
		{"fxtract", {0xd9, 0xf4}}, {"fscale", {0xd9, 0xfd}}, {"fprem", {0xd9, 0xf8}}, {"fcompp", {0xde, 0xd9}}, {"fcomip", {0xdf, 0xf1}},
		{"fcmove", {0xda, 0xc9}}, {"ffree st(1)", {0xdd, 0xc1}}, {"fincstp", {0xd9, 0xf7}}, {"fdecstp", {0xd9, 0xf6}},
	};
	std::vector<std::string> problems;
	CpuState &state = runtime.state();
	for (const Case &item : cases) {
		std::vector<uint8_t> code = item.code;
		code.push_back(0xc3);
		const uint64_t address = add(code);
		// ST(0) and ST(1) full by either TOP, so that the wrong one finds values too; then full by the wrong one alone.
		for (const uint8_t tags : {0xd8, 0x38}) {
			X87State left[2];
			uint8_t memory[2][256];
			uint64_t flags[2];
			for (const bool agree : {true, false}) {
				const double wide = 2.5;
				const float narrow = 1.25;
				const uint64_t extended[2] = {0xc000000000000000, 0x4001};
				const int32_t integer = 7;
				std::memset(buffer_host, 0, 256);
				std::memcpy(buffer_host, &wide, 8);
				std::memcpy(buffer_host + 0x10, &narrow, 4);
				std::memcpy(buffer_host + 0x20, extended, 10);
				std::memcpy(buffer_host + 0x30, &integer, 4);
				state.gpr[rsp] = stack_top;
				state.gpr[r15] = buffer;
				state.nzcv = 1ull << 30;
				state.parity_source = state.adjust_source = 0;
				state.x87 = X87State{};
				state.x87.fsw = static_cast<uint16_t>((agree ? 6 : 3) << 11);
				state.x87.top = 6;
				state.x87.ftw = tags;
				for (unsigned r = 0; r < 8; ++r) {
					state.x87.st[r][0] = uint64_t(1) << 63 | uint64_t(r) << 60;
					// By the wrong TOP ST(0) is the larger of the two, by the right one the smaller: fprem and the compares tell.
					state.x87.st[r][1] = 0x3fff + (r == 3 ? 9 : r);
				}
				const ExitReason reason = runtime.call(address).reason;
				if (reason != ExitReason::returned)
					problems.push_back(std::string(item.name) + ": exit " + std::to_string(static_cast<unsigned>(reason)));
				// TOP in FSW is right again where the instruction moved it, and as it was elsewhere.
				left[agree] = state.x87;
				left[agree].fsw &= 0xc7ff;
				std::memcpy(memory[agree], buffer_host, 256);
				flags[agree] = flags_of(state);
			}
			if (std::memcmp(&left[0], &left[1], sizeof left[0]) != 0 || std::memcmp(memory[0], memory[1], 256) != 0 || flags[0] != flags[1])
				problems.push_back(std::string(item.name) + " took TOP from FSW: top " + std::to_string(left[0].top) + ", tags " +
					std::to_string(left[0].ftw) + ", expected " + std::to_string(left[1].top) + ", " + std::to_string(left[1].ftw));
		}
	}
	return problems;
}

// Code that counts its calls and goes on at target: it stands in for a pointer to the x87 core in CpuState. cache is the runtime's.
struct CountingEntry {
	uint64_t &calls;
	uint64_t address;
};

inline CountingEntry counting_entry(CodeAllocator &cache, uint64_t target)
{
	const CodeAllocator::Data counter = cache.allocate_data(16);
	a64::Assembler a;
	a.mov_imm(17, counter.address);
	a.ldr(10, 17, 0, 8);
	a.add_imm(10, 10, 1);
	a.str(10, 17, 0, 8);
	// The registers a gate need not keep.
	a.mov_imm(7, 0x7777);
	a.mov_imm(6, 0x6666);
	a.mov_imm(17, target);
	a.br(17);
	uint8_t *const code = cache.allocate(a.words.size() * 4);
	cache.write(code, a.words.data(), a.words.size() * 4);
	return {*static_cast<uint64_t *>(counter.host), reinterpret_cast<uint64_t>(code)};
}

// Code that calls the x87 core at target and then changes every register the core may change, and the flags, which the core itself does
// only in part: it stands in for CpuState::x87_core.
inline uint64_t clobbering_entry(CodeAllocator &cache, uint64_t target)
{
	a64::Assembler a;
	a.str_pre(30, a64::sp, -16);
	a.mov_imm(17, target);
	a.blr(17);
	for (uint8_t reg = 1; reg < 18; ++reg)
		a.mov_imm(reg, 0xbad0000000000000 + reg);
	a.mov_imm(17, 0xf0000000);
	a.msr_nzcv(17);
	a.ldr_post(30, a64::sp, 16);
	a.ret();
	uint8_t *const code = cache.allocate(a.words.size() * 4);
	cache.write(code, a.words.data(), a.words.size() * 4);
	return reinterpret_cast<uint64_t>(code);
}

// The oracle passes whether an instruction calls the x87 core or not. Which ones do: a gate that counts and goes on to the real one
// stands in for CpuState::x87_gate.
inline std::vector<std::string> check_core_calls(Runtime &runtime, CodeAllocator &cache,
	const std::function<uint64_t(const std::vector<uint8_t> &)> &add, uint64_t stack_top, uint64_t buffer, uint8_t *buffer_host)
{
	std::vector<std::string> problems;
	CpuState &state = runtime.state();
	const uint64_t gate = state.x87_gate;
	const CountingEntry counting = counting_entry(cache, gate);
	uint64_t &calls = counting.calls;
	state.x87_gate = counting.address;

	auto run = [&](std::vector<uint8_t> code) {
		state.gpr[rsp] = stack_top;
		state.gpr[r15] = buffer;
		state.x87 = X87State{};
		const uint64_t doubles[] = {0x3ff8000000000000, 0, 1, 0x7ff0000000000000, 0x7ff8000000000001};
		const uint32_t singles[] = {0x40200000, 0, 1, 0x7f800000, 0x7fc00001};
		const uint64_t three[] = {0xc000000000000000, 0x4000};
		std::memset(buffer_host, 0, 256);
		std::memcpy(buffer_host, doubles, sizeof doubles);
		std::memcpy(buffer_host + 0x30, singles, sizeof singles);
		std::memcpy(buffer_host + 0x50, three, 10);
		calls = 0;
		code.push_back(0xc3);
		return runtime.call(add(code)).reason;
	};
	struct Case {
		const char *name;
		std::vector<uint8_t> code;
		uint64_t calls;
	};
	const std::vector<Case> cases = {
		{"fld m64", {0x41, 0xdd, 0x07}, 0},
		{"fld m32", {0x41, 0xd9, 0x47, 0x30}, 0},
		{"fld m80", {0x41, 0xdb, 0x6f, 0x50}, 0},
		{"fld1", {0xd9, 0xe8}, 0},
		{"fldz", {0xd9, 0xee}, 0},
		{"fld st(1)", {0xd9, 0xe8, 0xd9, 0xee, 0xd9, 0xc1}, 0},
		{"fxch st(1)", {0xd9, 0xe8, 0xd9, 0xee, 0xd9, 0xc9}, 0},
		{"fst st(3)", {0xd9, 0xe8, 0xdd, 0xd3}, 0},
		{"fstp st(0)", {0xd9, 0xe8, 0xdd, 0xd8}, 0},
		{"fstp st(1)", {0xd9, 0xe8, 0xd9, 0xee, 0xdd, 0xd9}, 0},
		{"fstp m80", {0xd9, 0xe8, 0x41, 0xdb, 0x7f, 0x60}, 0},
		{"fld m64 of zero", {0x41, 0xdd, 0x47, 0x08}, 1},
		{"fld m64 of a denormal", {0x41, 0xdd, 0x47, 0x10}, 1},
		{"fld m64 of an infinity", {0x41, 0xdd, 0x47, 0x18}, 1},
		{"fld m64 of a NaN", {0x41, 0xdd, 0x47, 0x20}, 1},
		{"fld m32 of zero", {0x41, 0xd9, 0x47, 0x34}, 1},
		{"fld m32 of a denormal", {0x41, 0xd9, 0x47, 0x38}, 1},
		{"fld m32 of an infinity", {0x41, 0xd9, 0x47, 0x3c}, 1},
		{"fld m32 of a NaN", {0x41, 0xd9, 0x47, 0x40}, 1},
		{"fld1 onto a full stack",
			{0xd9, 0xe8, 0xd9, 0xe8, 0xd9, 0xe8, 0xd9, 0xe8, 0xd9, 0xe8, 0xd9, 0xe8, 0xd9, 0xe8, 0xd9, 0xe8, 0xd9, 0xe8}, 1},
		{"fld st(1), empty", {0xd9, 0xe8, 0xd9, 0xc1}, 1},
		{"fxch st(1), empty", {0xd9, 0xe8, 0xd9, 0xc9}, 1},
		{"fst st(1) of an empty register", {0xdd, 0xd1}, 1},
		{"fstp m80 of an empty register", {0x41, 0xdb, 0x7f, 0x60}, 1},
		{"fadd", {0xd9, 0xe8, 0xd8, 0xc0}, 1},
	};
	for (const Case &item : cases) {
		const ExitReason reason = run(item.code);
		if (reason != ExitReason::returned || calls != item.calls)
			problems.push_back(std::string(item.name) + ": exit " + std::to_string(static_cast<unsigned>(reason)) + ", " +
				std::to_string(calls) + " calls of the x87 core, expected " + std::to_string(item.calls));
	}

	// A RIP-relative address computed before a call of the core is right after it too: fld qword [rip + k] twice, fstp tbyte [r15 + 0x60];
	// ret; k: the least denormal.
	run({0xdd, 0x05, 0x0c, 0, 0, 0, 0xdd, 0x05, 0x06, 0, 0, 0, 0x41, 0xdb, 0x7f, 0x60, 0xc3, 0x90, 1, 0, 0, 0, 0, 0, 0, 0});
	uint64_t significand;
	uint16_t exponent;
	std::memcpy(&significand, buffer_host + 0x60, 8);
	std::memcpy(&exponent, buffer_host + 0x68, 2);
	if (calls != 2 || significand != uint64_t(1) << 63 || exponent != 0x3bcd)
		problems.push_back("the second load of one denormal gave " + std::to_string(significand) + ", " + std::to_string(exponent) + " after " +
			std::to_string(calls) + " calls");
	state.x87_gate = gate;
	return problems;
}

// Consecutive x87 instructions that call the core more than once: the registers it may use are saved before the first call and come back
// after the last, so in between they are in CpuState alone. The gate, which saves them for one call, must not run, but the entry behind it;
// and what is in them must reach every operand's address, the instructions after, and an #MF on the way, whatever the core leaves there.
inline std::vector<std::string> check_regions(Runtime &runtime, CodeAllocator &cache,
	const std::function<uint64_t(const std::vector<uint8_t> &)> &add, uint64_t stack_top, uint64_t buffer, uint8_t *buffer_host)
{
	std::vector<std::string> problems;
	CpuState &state = runtime.state();
	const uint64_t gate = state.x87_gate, core = state.x87_core;
	const CountingEntry counting = counting_entry(cache, gate), direct = counting_entry(cache, clobbering_entry(cache, core));
	state.x87_gate = counting.address;
	state.x87_core = direct.address;
	constexpr uint8_t kept[] = {rax, rcx, rdx, 8, 9, 10, 11};
	constexpr uint8_t rdi = 7;
	const auto number = [](uint64_t value) {
		char text[24];
		std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(value));
		return std::string(text);
	};
	// The registers a program must leave.
	uint64_t expected[16];
	// Slot i of the buffer holds the double 2^i, but for slot 7, zero; the seven registers point at slots 0-6, or hold those indices.
	const auto prepare = [&](bool indices) {
		std::memset(buffer_host, 0, 256);
		for (unsigned i = 0; i < 7; ++i) {
			const double value = 1 << i;
			std::memcpy(buffer_host + 8 * i, &value, 8);
		}
		for (unsigned r = 0; r < 16; ++r)
			state.gpr[r] = 0x1111111111111111 * r + 0x0123456789abcdef;
		for (unsigned i = 0; i < 7; ++i)
			state.gpr[kept[i]] = indices ? i : buffer + 8 * i;
		state.gpr[rdi] = 1ull << 63;
		state.gpr[rsp] = stack_top;
		state.gpr[r15] = buffer;
		state.nzcv = 1ull << 31 | 1ull << 28;
		state.parity_source = 3;
		state.adjust_source = 0x10;
		state.x87 = X87State{};
		std::memcpy(expected, state.gpr, sizeof expected);
		counting.calls = direct.calls = 0;
	};
	const auto check = [&](const std::string &name, uint64_t flags, uint64_t calls) {
		for (unsigned r = 0; r < 16; ++r)
			if (state.gpr[r] != expected[r])
				problems.push_back(name + ": register " + std::to_string(r) + " is " + number(state.gpr[r]));
		if (flags_of(state) != flags)
			problems.push_back(name + ": the flags are " + number(flags_of(state)) + ", not " + number(flags));
		if (counting.calls)
			problems.push_back(name + ": the registers were saved for one call " + std::to_string(counting.calls) + " times");
		if (direct.calls != calls)
			problems.push_back(name + ": " + std::to_string(direct.calls) + " calls without saves, expected " + std::to_string(calls));
	};
	// What add rdi, rdi leaves for 2^63, besides 0: CF and OF, with C in the other form than the core knows.
	constexpr uint64_t carried = CF | OF | ZF | PF;

	// add rdi, rdi; fldz; fadd st, st, a call before the first operand; for each register R: OP qword [R] or [r15 + R * 8];
	// fstp qword [r15 + 0x80]; ret, OP adding in one instruction, or loading (inline) and adding with faddp.
	for (const bool index : {false, true})
		for (const bool load : {false, true}) {
			prepare(index);
			expected[rdi] = 0;
			std::vector<uint8_t> code = {0x48, 0x01, 0xff, 0xd9, 0xee, 0xd8, 0xc0};
			const auto put = [&](std::initializer_list<unsigned> bytes) {
				for (const unsigned byte : bytes)
					code.push_back(static_cast<uint8_t>(byte));
			};
			for (const uint8_t reg : kept) {
				const unsigned low = reg & 7u, high = reg >> 3;
				const unsigned op = load ? 0xdd : 0xdc;
				if (index)
					put({0x41 | high << 1, op, 0x04, 0xc7 | low << 3});
				else
					put({0x40 | high, op, low});
				if (load)
					put({0xde, 0xc1});
			}
			put({0x41, 0xdd, 0x9f, 0x80, 0, 0, 0, 0xc3});
			const RunResult result = runtime.call(add(code));
			double sum;
			std::memcpy(&sum, buffer_host + 0x80, 8);
			const std::string name = std::string(load ? "fld and faddp" : "fadd") + " with each register as " + (index ? "index" : "base");
			if (result.reason != ExitReason::returned || sum != 127)
				problems.push_back(name + ": exit " + std::to_string(static_cast<unsigned>(result.reason)) + ", sum " + std::to_string(sum));
			check(name, carried, 9);
		}

	// Between two calls, an inline load that its slow path finishes, of zero through RCX, then of 2 through the same register: add rdi, rdi;
	// fld1; fadd st, st; fld qword [rcx + 48]; fld qword [rcx]; faddp; faddp; fmul qword [rdx]; fstp qword [r15 + 0x80]; ret.
	prepare(false);
	expected[rdi] = 0;
	RunResult result = runtime.call(add({0x48, 0x01, 0xff, 0xd9, 0xe8, 0xd8, 0xc0, 0xdd, 0x41, 0x30, 0xdd, 0x01, 0xde, 0xc1, 0xde, 0xc1, 0xdc,
		0x0a, 0x41, 0xdd, 0x9f, 0x80, 0, 0, 0, 0xc3}));
	double value;
	std::memcpy(&value, buffer_host + 0x80, 8);
	if (result.reason != ExitReason::returned || value != 16)
		problems.push_back("a load of zero between two calls: exit " + std::to_string(static_cast<unsigned>(result.reason)) + ", " +
			std::to_string(value));
	check("a load of zero between two calls", carried, 6);

	// A RIP-relative address kept across the slow path of an inline load: add rdi, rdi; fld1; fadd st, st; fld qword [rip + k] twice; faddp;
	// faddp; fstp qword [r15 + 0x80]; ret; k: dq 0
	prepare(false);
	expected[rdi] = 0;
	result = runtime.call(add({0x48, 0x01, 0xff, 0xd9, 0xe8, 0xd8, 0xc0, 0xdd, 0x05, 0x12, 0, 0, 0, 0xdd, 0x05, 0x0c, 0, 0, 0, 0xde, 0xc1, 0xde,
		0xc1, 0x41, 0xdd, 0x9f, 0x80, 0, 0, 0, 0xc3, 0, 0, 0, 0, 0, 0, 0, 0}));
	std::memcpy(&value, buffer_host + 0x80, 8);
	if (result.reason != ExitReason::returned || value != 2)
		problems.push_back("two loads of one zero between two calls: exit " + std::to_string(static_cast<unsigned>(result.reason)) + ", " +
			std::to_string(value));
	check("two loads of one zero between two calls", carried, 6);

	// Segment bases and a 32-bit address, whose register has bits above it: add rdi, rdi; fld1; fadd st, st; fadd qword gs:[rcx];
	// fadd qword fs:[rdx]; fadd qword gs:[eax]; fstp qword [r15 + 0x80]; ret.
	prepare(false);
	const uint64_t gs_base = state.gs_base, fs_base = state.fs_base;
	state.gs_base = state.fs_base = buffer;
	expected[rcx] = state.gpr[rcx] = 8;
	expected[rdx] = state.gpr[rdx] = 16;
	expected[rax] = state.gpr[rax] = 0x7654321000000018;
	expected[rdi] = 0;
	result = runtime.call(add({0x48, 0x01, 0xff, 0xd9, 0xe8, 0xd8, 0xc0, 0x65, 0xdc, 0x01, 0x64, 0xdc, 0x02, 0x65, 0x67, 0xdc, 0x00, 0x41, 0xdd,
		0x9f, 0x80, 0, 0, 0, 0xc3}));
	state.gs_base = gs_base;
	state.fs_base = fs_base;
	std::memcpy(&value, buffer_host + 0x80, 8);
	if (result.reason != ExitReason::returned || value != 16)
		problems.push_back("fs:, gs: and 32-bit addresses: exit " + std::to_string(static_cast<unsigned>(result.reason)) + ", " +
			std::to_string(value));
	check("fs:, gs: and 32-bit addresses", carried, 5);

	// #MF: add rdi, rdi; fld1; fldz; fdivp, which divides by zero, unmasked; then what finds it pending: in the last call, before others, in
	// an inline instruction, and after fnstsw ax, which does not wait and writes AX.
	struct Pending {
		const char *name;
		std::vector<uint8_t> code;
		uint64_t at;
		bool stores_status;
	};
	const std::vector<Pending> stops = {
		{"#MF in the last call", {0xd8, 0xc0}, 0, false},
		{"#MF before two more calls", {0xd8, 0xc0, 0xd8, 0xc8, 0xd8, 0xc8}, 0, false},
		{"#MF in a call with an operand in memory", {0xdc, 0x01, 0xd8, 0xc8}, 0, false},
		{"#MF in an inline load", {0xdd, 0x01, 0xd8, 0xc0}, 0, false},
		{"#MF after fnstsw ax", {0xdf, 0xe0, 0xd8, 0xc0}, 2, true},
	};
	for (const Pending &stop : stops) {
		prepare(false);
		state.x87.fcw = 0x37b;
		std::vector<uint8_t> code = {0x48, 0x01, 0xff, 0xd9, 0xe8, 0xd9, 0xee, 0xde, 0xf9};
		const uint64_t at = code.size() + stop.at;
		code.insert(code.end(), stop.code.begin(), stop.code.end());
		// cmp rbx, rbx; mov ecx, 1; ret
		code.insert(code.end(), {0x48, 0x39, 0xdb, 0xb9, 1, 0, 0, 0, 0xc3});
		const uint64_t address = add(code);
		result = runtime.call(address);
		if (result.reason != ExitReason::fault || result.value != address + at || state.exit_info != uint64_t(FaultKind::x87))
			problems.push_back(std::string(stop.name) + ": exit " + std::to_string(static_cast<unsigned>(result.reason)) + " at " +
				number(result.value - address));
		expected[rdi] = 0;
		if (stop.stores_status)
			expected[rax] = (expected[rax] & ~uint64_t(0xffff)) | state.x87.fsw;
		check(stop.name, carried, stop.stores_status ? 3 : 2);
	}

	// Flags written and read by the core within a region, and after it: fld1; fldz; fcomi st, st(1) (0 below 1: CF); fcmovb st, st(1);
	// fstp qword [r15 + 0x80]; setb bl; ret.
	prepare(false);
	result = runtime.call(add({0xd9, 0xe8, 0xd9, 0xee, 0xdb, 0xf1, 0xda, 0xc1, 0x41, 0xdd, 0x9f, 0x80, 0, 0, 0, 0x0f, 0x92, 0xc3, 0xc3}));
	std::memcpy(&value, buffer_host + 0x80, 8);
	if (result.reason != ExitReason::returned || value != 1 || (state.gpr[rbx] & 0xff) != 1)
		problems.push_back("fcomi, fcmovb and setb: exit " + std::to_string(static_cast<unsigned>(result.reason)) + ", " + std::to_string(value) +
			", bl " + number(state.gpr[rbx] & 0xff));
	expected[rbx] = state.gpr[rbx];
	check("fcomi, fcmovb and setb", CF, 3);
	state.x87_gate = gate;
	state.x87_core = core;
	return problems;
}

}

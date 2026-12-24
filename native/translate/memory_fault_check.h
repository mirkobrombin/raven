#pragma once

// Guest memory accesses that fault, shared by the in-process test (memory_fault_test) and the vCPU one (hvf_memory_fault_test). One
// instruction of every shape the translator has code for, out of the decoder's corpus and of all opcodes, runs between others with its
// operand on a page that cannot be read, on one that cannot be written, or across two pages of which one can. When it faults, the run must
// end at that instruction with the guest as it was before it, and going on from there once the page is accessible must leave exactly what a
// run without a fault leaves. The second also holds what the first cannot look at: flags the translator did not compute because nothing
// reads them. Whether the access was a read or a write, and which operands raise #GP when they are not aligned, must be what an x86 CPU
// said of the same case (testdata/x86_fault_access.txt).

#include "cpu_state.h"
#include "locked.h"
#include "runtime.h"
#include "string_compare.h"
#include "x86_decoder.h"
#include "x87.h"
#include "xsave.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace raven::translate::memory_fault {

enum class Protection : uint8_t { none, read, read_write };

// The guest memory the cases use, in one range so that RIP-relative operands reach all of it: x64 code, a page that is always
// accessible, and twice two pages next to each other, for operands and for stacks.
struct Ground {
	Runtime &runtime;
	// The guest thread that runs the cases.
	Runtime::Thread &thread;
	// Guest address and this process's alias of the range, and the size of what protect works on.
	uint64_t base;
	uint8_t *host;
	uint64_t page;
	static constexpr uint64_t code_size = 32 << 20;
	// page: 0 and 1 before and after the operands' boundary, 2 and 3 the stacks'.
	std::function<void(uint64_t address, Protection)> protect;
	// Whether the CPU ignores an address's top byte, as it does for a process: then what is not canonical there alone is not seen.
	bool top_byte_ignored;
	// How often the fault handler was called.
	unsigned faults = 0;
	// Takes a fault instead of leave_at_fault, when set and when it returns true: the thread goes on with registers.
	std::function<bool(HostRegisters &registers, uint64_t address)> before_fault;
	// Called once leave_at_fault has taken a fault, before the thread goes on with registers.
	std::function<void(const HostRegisters &registers)> after_fault;

	static constexpr uint64_t size(uint64_t page) { return code_size + 8 * page; }
	uint64_t data() const { return base + code_size; }
	uint64_t operands() const { return data() + 3 * page; }
	uint64_t stacks() const { return data() + 6 * page; }
	uint64_t page_at(unsigned number) const { return data() + (number < 2 ? 2 + number : 3 + number) * page; }
	uint8_t *at(uint64_t address) const { return host + (address - base); }

	size_t used = 0;
	// Where add puts code next.
	uint64_t next() const { return base + used; }
	uint64_t add(const std::vector<uint8_t> &code)
	{
		const uint64_t address = next();
		std::memcpy(host + used, code.data(), code.size());
		used += (code.size() + 15) & ~size_t(15);
		return address;
	}
	// What the fault handler does. True: go on with registers.
	bool fault(HostRegisters &registers, uint64_t address, bool write)
	{
		++faults;
		if (before_fault && before_fault(registers, address))
			return true;
		if (!thread.leave_at_fault(registers, address, write))
			return false;
		if (after_fault)
			after_fault(registers);
		return true;
	}
};

struct Guest {
	uint64_t gpr[16] = {};
	uint64_t nzcv = 0, parity = 0, adjust = 0;
	uint32_t direction = 0, mxcsr = 0x1f80;
	uint64_t system = 0;
	uint64_t xmm[16][2] = {}, ymm_high[16][2] = {};
	X87State x87;
};

inline unsigned flags_of(const Guest &guest)
{
	return static_cast<unsigned>(guest.nzcv >> 28 & 15) | (__builtin_popcountll(guest.parity & 0xff) % 2 == 0 ? 16u : 0u) |
		((guest.parity ^ guest.adjust) & 16 ? 32u : 0u);
}

// The bytes around both boundaries, which the cases read and write.
constexpr uint64_t window = 1024;
using Memory = std::array<uint8_t, 4 * window>;

struct Outcome {
	RunResult result;
	// CpuState::exit_info: the address of a memory fault, or which FaultKind.
	uint64_t info = 0;
	Guest guest;
	Memory memory;
};

inline std::string number(uint64_t value)
{
	char text[32];
	std::snprintf(text, sizeof text, "%#llx", static_cast<unsigned long long>(value));
	return text;
}

// What differs, or nothing.
inline std::string difference(const Guest &got, const Guest &expected, bool flags)
{
	for (unsigned r = 0; r < 16; ++r)
		if (got.gpr[r] != expected.gpr[r])
			return "register " + std::to_string(r) + " is " + number(got.gpr[r]) + ", not " + number(expected.gpr[r]);
	if (flags && flags_of(got) != flags_of(expected))
		return "flags (AF PF N Z C V) are " + number(flags_of(got)) + ", not " + number(flags_of(expected));
	if (got.direction != expected.direction || got.system != expected.system)
		return "DF, AC or ID differ";
	if (got.mxcsr != expected.mxcsr)
		return "MXCSR is " + number(got.mxcsr) + ", not " + number(expected.mxcsr);
	for (unsigned r = 0; r < 16; ++r) {
		if (std::memcmp(got.xmm[r], expected.xmm[r], 16) != 0)
			return "XMM" + std::to_string(r) + " differs";
		if (std::memcmp(got.ymm_high[r], expected.ymm_high[r], 16) != 0)
			return "the upper half of YMM" + std::to_string(r) + " differs";
	}
	if (std::memcmp(&got.x87, &expected.x87, sizeof got.x87) != 0)
		return "the x87 state differs: FSW " + number(got.x87.fsw) + ", not " + number(expected.x87.fsw) + ", tags " + number(got.x87.ftw) +
			", not " + number(expected.x87.ftw);
	return {};
}

inline std::string difference(const Memory &got, const Memory &expected)
{
	for (size_t i = 0; i < got.size(); ++i)
		if (got[i] != expected[i])
			return std::string(i < 2 * window ? "operand" : "stack") + " byte " + std::to_string(int64_t(i % (2 * window)) - int64_t(window)) +
				" from the boundary is " + number(got[i]) + ", not " + number(expected[i]);
	return {};
}

struct Report {
	// refused: #GP, or #SS. progressed: the faults of instructions that keep what they did before them.
	size_t runs = 0, faults = 0, refused = 0, failures = 0, shapes = 0, progressed = 0;
	std::map<std::string, size_t> failed;
	void fail(const std::string &what, const std::string &problem)
	{
		if (failures++ < 25)
			std::fprintf(stderr, "FAIL: %s: %s\n", what.c_str(), problem.c_str());
		++failed[what.substr(0, what.find(' ', what.rfind("lock ", 0) == 0 || what.rfind("rep ", 0) == 0 ? 5 : 0))];
	}
	int print(const char *where) const
	{
		for (const auto &[name, count] : failed)
			std::fprintf(stderr, "%s: %zu failures\n", name.c_str(), count);
		std::printf("%s: %zu shapes, %zu runs, %zu of them faulted, %zu raised #GP or #SS, %zu failures\n", where, shapes, runs, faults,
			refused, failures);
		return failures == 0 ? 0 : 1;
	}
};

// What an x86 CPU does in the cases with a key (Checker::Case::access): whether their faults are writes, and whether an operand at an
// address that is no multiple of its size raises #GP, whatever its page allows. raises: they are no page faults but that.
struct Access {
	bool write = false, aligned = false;
	std::optional<FaultKind> raises;
};
using Accesses = std::map<std::string, Access>;

inline Accesses read_accesses(const char *file)
{
	Accesses accesses;
	std::ifstream in(file);
	for (std::string line; std::getline(in, line);) {
		if (line.starts_with('#'))
			continue;
		const size_t tab = std::min(line.find('\t'), line.size());
		std::string value = line.substr(std::min(tab + 1, line.size()));
		const bool aligned = value.ends_with(", aligned");
		if (aligned)
			value.resize(value.size() - std::strlen(", aligned"));
		Access access{value == "write", aligned, std::nullopt};
		if (value == "#GP")
			access.raises = FaultKind::general_protection;
		else if (value == "#SS")
			access.raises = FaultKind::stack;
		else if (value != "read" && value != "write")
			throw std::runtime_error(std::string(file) + ": neither read, write nor an exception: " + line);
		if (!accesses.emplace(line.substr(0, tab), access).second)
			throw std::runtime_error(std::string(file) + ": a second time: " + line);
	}
	return accesses;
}

class Checker {
public:
	Checker(Ground &ground, Report &report, const Accesses &accesses, uint64_t seed = 20261224)
		: ground(ground), report(report), accesses(accesses)
	{
		// mov rsp, [data + 8]; jmp [data]: Runtime::call pushes its return address on a stack of its own first.
		std::vector<uint8_t> code = {0x48, 0x8b, 0x25};
		append(code, ground.data() + 8 - (ground.next() + 7));
		code.insert(code.end(), {0xff, 0x25});
		append(code, ground.data() - (ground.next() + 13));
		entry = ground.add(code);
		std::mt19937_64 random(seed);
		for (uint8_t &byte : pattern)
			byte = static_cast<uint8_t>(random());
		for (unsigned r = 0; r < 16; ++r) {
			start.gpr[r] = random();
			// Numbers of moderate size, for the instructions that take them as singles or doubles.
			for (uint64_t *half : {start.xmm[r], start.ymm_high[r]})
				for (unsigned i = 0; i < 2; ++i)
					half[i] = (random() & 0x807fffff807fffffull) | 0x4000000040000000ull;
		}
		start.nzcv = 0x90000000;
		start.parity = 0x31;
		start.adjust = 0x20;
		// Four full registers of eight, TOP at the first.
		start.x87.load_status(4 << 11);
		start.x87.ftw = 0xf0;
		for (unsigned r = 0; r < 8; ++r) {
			start.x87.st[r][0] = random() | uint64_t(1) << 63;
			start.x87.st[r][1] = 0x3ff8 + r;
		}
	}

	const Guest &initial() const { return start; }
	Memory &contents() { return pattern; }

	Outcome run(uint64_t target, const Guest &from)
	{
		CpuState &cpu = ground.thread.state();
		std::memcpy(cpu.gpr, from.gpr, sizeof cpu.gpr);
		cpu.nzcv = from.nzcv;
		cpu.parity_source = from.parity;
		cpu.adjust_source = from.adjust;
		cpu.direction = from.direction;
		cpu.mxcsr = from.mxcsr;
		cpu.rflags_system = from.system;
		std::memcpy(cpu.xmm, from.xmm, sizeof cpu.xmm);
		std::memcpy(cpu.ymm_high, from.ymm_high, sizeof cpu.ymm_high);
		cpu.x87 = from.x87;
		cpu.gs_base = segment_base;
		cpu.fs_base = 2 * segment_base;
		std::memcpy(ground.at(ground.data()), &target, 8);
		std::memcpy(ground.at(ground.data() + 8), &from.gpr[rsp], 8);
		// Something for the instructions before the case's to load.
		const double doubles[] = {1.75, -2.5};
		std::memcpy(ground.at(ground.data() + 32), doubles, sizeof doubles);
		cpu.gpr[rsp] = ground.data() + ground.page;
		Outcome outcome;
		outcome.result = ground.thread.call(entry);
		outcome.info = cpu.exit_info;
		Guest &to = outcome.guest;
		std::memcpy(to.gpr, cpu.gpr, sizeof cpu.gpr);
		to.gpr[rsp] = outcome.result.rsp;
		to.nzcv = cpu.nzcv;
		to.parity = cpu.parity_source;
		to.adjust = cpu.adjust_source;
		to.direction = cpu.direction;
		to.mxcsr = cpu.mxcsr;
		to.system = cpu.rflags_system;
		std::memcpy(to.xmm, cpu.xmm, sizeof cpu.xmm);
		std::memcpy(to.ymm_high, cpu.ymm_high, sizeof cpu.ymm_high);
		to.x87 = cpu.x87;
		return outcome;
	}

	void set_memory(const Memory &memory)
	{
		std::memcpy(ground.at(ground.operands() - window), memory.data(), 2 * window);
		std::memcpy(ground.at(ground.stacks() - window), memory.data() + 2 * window, 2 * window);
	}
	void read_memory(Memory &memory)
	{
		std::memcpy(memory.data(), ground.at(ground.operands() - window), 2 * window);
		std::memcpy(memory.data() + 2 * window, ground.at(ground.stacks() - window), 2 * window);
	}

	// One instruction, or a few of which only the last may touch the protected pages, between others.
	struct Case {
		std::string text;
		// The code before it, for the address it goes to: it has RIP-relative operands.
		std::function<std::vector<uint8_t>(uint64_t)> before;
		std::vector<uint8_t> code, after;
		Guest guest;
		std::vector<std::pair<unsigned, Protection>> pages;
		// Whether it must fault; without it, it must when a run without protection writes to a page that is now read-only.
		bool faults = false;
		// What a rep string instruction or a gather has done when it faults: makes it of the state and the memory before it.
		std::function<void(Guest &, Memory &)> progress;
		// Several stores of which the first may be done.
		bool partial = false;
		// Where in contents() the address of what follows goes, the target of an indirect branch or the return address; or value.
		std::optional<size_t> next;
		std::optional<uint64_t> value;
		// The operand's bytes, when they are known: the address of a fault is one of them, and first when that is known too.
		uint64_t operand = 0, size = 0, first = 0;
		// What decides whether the fault is a write, for x86_fault_access.txt: the instruction and which operand is in memory; or the
		// whole of text where that is not enough.
		std::string access;
	};

	void check(const Case &item)
	{
		const std::optional<Placed> placed = place(item);
		if (!placed)
			return;
		const uint64_t whole = placed->whole;
		const size_t offset = placed->offset;
		const Outcome &before = placed->before;
		Memory memory = placed->memory;
		const uint64_t at = whole + offset;
		Outcome expected = run(whole, item.guest);
		read_memory(expected.memory);
		if (expected.result.reason == ExitReason::memory_fault)
			return report.fail(item.text, "it faults at " + number(expected.info) + " with every page accessible");
		const auto found = accesses.find(item.access);
		const bool known = found != accesses.end();
		const Access access = known ? found->second : Access{};
		const auto refused = [&](const Outcome &outcome) {
			return outcome.result.reason == ExitReason::fault && outcome.info == uint64_t(FaultKind::general_protection);
		};
		const bool refuses = cases ? refused(expected) : access.aligned && item.operand % item.size;
		bool must_fault = item.faults;
		for (const auto &[page, protection] : item.pages)
			if (protection == Protection::read)
				must_fault |= std::memcmp(&expected.memory[page * window], &memory[page * window], window) != 0;

		set_memory(memory);
		for (const auto &[page, protection] : item.pages)
			ground.protect(ground.page_at(page), protection);
		Outcome outcome = run(whole, item.guest);
		for (const auto &[page, protection] : item.pages)
			ground.protect(ground.page_at(page), Protection::read_write);
		read_memory(outcome.memory);
		if (refuses) {
			// With its pages accessible or not.
			++report.refused;
			if (cases)
				write_case("case", item, *placed, &outcome);
			for (const Outcome &end : {expected, outcome}) {
				if (!refused(end) || end.result.value != at)
					return report.fail(item.text, "it did not raise #GP (exit " + reason(end) + ")");
				std::string problem = difference(end.guest, before.guest, false);
				if (problem.empty())
					problem = difference(end.memory, memory);
				if (!problem.empty())
					return report.fail(item.text, "at the #GP " + problem);
			}
			return;
		}
		if (refused(expected))
			return report.fail(item.text, "it raised #GP, which no x86 CPU does");
		const bool faulted = outcome.result.reason == ExitReason::memory_fault;
		report.faults += faulted;
		if (must_fault && !faulted)
			return report.fail(item.text, "it did not fault (exit " + reason(outcome) + ")");
		if (cases)
			write_case("case", item, *placed, faulted ? &outcome : nullptr);
		std::string problem;
		if (faulted) {
			if (outcome.result.value != at)
				return report.fail(item.text, "rip is " + number(outcome.result.value - whole) + " from the start, not " +
					std::to_string(offset));
			const uint64_t address = outcome.info;
			if (std::none_of(item.pages.begin(), item.pages.end(),
				[&](const auto &page) { return address - ground.page_at(page.first) < ground.page; }))
				return report.fail(item.text, "the address is " + number(address) + ", on no protected page");
			if (item.size && address - item.operand >= item.size)
				return report.fail(item.text, "the address is " + number(address) + ", outside the operand at " + number(item.operand));
			if (!cases && !known)
				return report.fail(item.text, "no x86 CPU has run " + item.access);
			if (!cases && item.first && address != item.first)
				return report.fail(item.text, "the address is " + std::to_string(int64_t(address - item.first)) + " from the first that faults");
			if (!cases && outcome.result.write != access.write)
				return report.fail(item.text, std::string("the fault is a ") + (access.write ? "read, not a write" : "write, not a read"));
			Guest done = before.guest;
			if (item.progress) {
				item.progress(done, memory);
				++report.progressed;
			}
			problem = difference(outcome.guest, done, false);
			if (problem.empty() && !item.partial)
				problem = difference(outcome.memory, memory);
			if (!problem.empty())
				return report.fail(item.text, "at the fault " + problem);
			outcome = run(at, outcome.guest);
			read_memory(outcome.memory);
			problem = "after the fault ";
		}
		if (outcome.result.reason != expected.result.reason || outcome.result.value != expected.result.value)
			return report.fail(item.text, problem + "exit " + reason(outcome) + ", not " + reason(expected));
		std::string differs = difference(outcome.guest, expected.guest, true);
		if (differs.empty())
			differs = difference(outcome.memory, expected.memory);
		if (!differs.empty())
			report.fail(item.text, problem + differs);
	}

	// An instruction that ends in an exception with every page accessible: what the x86 CPU raised, or a page fault at item.first.
	void check_raised(const Case &item)
	{
		const std::optional<Placed> placed = place(item);
		if (!placed)
			return;
		const Outcome outcome = run(placed->whole, item.guest);
		Outcome after = outcome;
		read_memory(after.memory);
		const bool page_fault = outcome.result.reason == ExitReason::memory_fault, raised = outcome.result.reason == ExitReason::fault;
		report.faults += page_fault;
		report.refused += raised;
		if (cases)
			return write_case("raised", item, *placed, page_fault || raised ? &after : nullptr);
		const auto found = accesses.find(item.access);
		if (found == accesses.end())
			return report.fail(item.text, "no x86 CPU has run " + item.access);
		const Access &access = found->second;
		if (access.raises ? !raised || outcome.info != uint64_t(*access.raises) : !page_fault || outcome.info != item.first)
			return report.fail(item.text, "it ended with exit " + reason(outcome) + " and " + number(outcome.info) + ", not with " +
				(access.raises ? *access.raises == FaultKind::stack ? "#SS" : "#GP" : "a page fault at " + number(item.first)));
		if (outcome.result.value != placed->whole + placed->offset)
			return report.fail(item.text, "rip is " + number(outcome.result.value - placed->whole) + " from the start, not " +
				std::to_string(placed->offset));
		if (page_fault && outcome.result.write != access.write)
			return report.fail(item.text, std::string("the fault is a ") + (access.write ? "read, not a write" : "write, not a read"));
		std::string problem = difference(outcome.guest, placed->before.guest, false);
		if (problem.empty() && !item.partial)
			problem = difference(after.memory, placed->memory);
		if (!problem.empty())
			report.fail(item.text, "at the exception " + problem);
	}

	// Writes the cases for testdata/x86_fault_replay.c, which runs them on an x86 CPU: one line each, after the state they all start from
	// but for what the line says. Then accesses is not needed.
	void write_cases(std::FILE *file)
	{
		cases = file;
		std::fprintf(file, "base %llx %llx\ngpr", static_cast<unsigned long long>(ground.base), static_cast<unsigned long long>(ground.page));
		for (const uint64_t value : start.gpr)
			put(value);
		std::fprintf(file, "\nflags %x\nvectors", flags_of(start));
		for (unsigned r = 0; r < 16; ++r)
			put_vector(start, r);
		std::fprintf(file, "\nx87 %x %x", unsigned(start.x87.fcw), unsigned(start.x87.fsw));
		for (const auto &value : start.x87.st)
			put(value[0]), put(value[1]);
		std::fprintf(file, "\nmemory ");
		put_bytes(std::vector<uint8_t>(pattern.begin(), pattern.end()));
		std::fprintf(file, "\n");
	}

	// Code with an end the runtime reports: int3. Every flag counts as read there.
	static std::vector<uint8_t> ended(std::vector<uint8_t> code)
	{
		code.push_back(0xcc);
		return code;
	}
	static void append(std::vector<uint8_t> &code, uint64_t displacement)
	{
		for (unsigned i = 0; i < 4; ++i)
			code.push_back(static_cast<uint8_t>(displacement >> (8 * i)));
	}

private:
	static std::string reason(const Outcome &outcome)
	{
		return std::to_string(static_cast<unsigned>(outcome.result.reason)) + " at " + number(outcome.result.value);
	}

	// A case in the guest's memory: the code before the instruction alone, all of it, where in it the instruction is, and the guest and
	// the memory before it.
	struct Placed {
		uint64_t alone, whole;
		size_t offset;
		std::vector<uint8_t> bytes;
		Outcome before;
		Memory memory;
	};
	std::optional<Placed> place(const Case &item)
	{
		++report.runs;
		Placed placed{.alone = ground.add(ended(item.before(ground.next()))), .bytes = item.before(ground.next()), .memory = pattern};
		placed.offset = placed.bytes.size();
		placed.bytes.insert(placed.bytes.end(), item.code.begin(), item.code.end());
		if (item.next) {
			const uint64_t next = item.value.value_or(ground.next() + placed.bytes.size());
			std::memcpy(&placed.memory[*item.next], &next, 8);
		}
		placed.bytes.insert(placed.bytes.end(), item.after.begin(), item.after.end());
		placed.whole = ground.add(ended(placed.bytes));
		set_memory(placed.memory);
		placed.before = run(placed.alone, item.guest);
		if (placed.before.result.reason == ExitReason::breakpoint)
			return placed;
		report.fail(item.text, "the instructions before it ended with exit " + reason(placed.before));
		return std::nullopt;
	}
	void put(uint64_t value) { std::fprintf(cases, " %llx", static_cast<unsigned long long>(value)); }
	void put_vector(const Guest &guest, unsigned r)
	{
		for (const uint64_t half : {guest.xmm[r][0], guest.xmm[r][1], guest.ymm_high[r][0], guest.ymm_high[r][1]})
			put(half);
	}
	void put_bytes(const std::vector<uint8_t> &bytes)
	{
		for (const uint8_t byte : bytes)
			std::fprintf(cases, "%02x", byte);
	}
	static bool same_vector(const Guest &x, const Guest &y, unsigned r)
	{
		return std::memcmp(x.xmm[r], y.xmm[r], 16) == 0 && std::memcmp(x.ymm_high[r], y.ymm_high[r], 16) == 0;
	}
	void write_case(const char *kind, const Case &item, const Placed &at, const Outcome *fault)
	{
		const Memory &memory = at.memory;
		const Guest &before = at.before.guest;
		std::fprintf(cases, "%s %llx %llx %zu ", kind, static_cast<unsigned long long>(at.alone - ground.base),
			static_cast<unsigned long long>(at.whole - ground.base), at.offset);
		put_bytes(ended(item.before(at.alone)));
		std::fprintf(cases, " ");
		put_bytes(ended(at.bytes));
		uint64_t next = 0;
		if (item.next)
			std::memcpy(&next, &memory[*item.next], 8);
		std::fprintf(cases, " %x %x %lld", item.guest.direction, unsigned(item.guest.x87.ftw),
			item.next ? static_cast<long long>(*item.next) : -1);
		put(next);
		put(item.pages.size());
		for (const auto &[page, protection] : item.pages)
			put(page), put(static_cast<uint64_t>(protection));
		for (unsigned r = 0; r < 16; ++r)
			if (item.guest.gpr[r] != start.gpr[r])
				std::fprintf(cases, " g%x", r), put(item.guest.gpr[r]);
		for (unsigned r = 0; r < 16; ++r)
			if (!same_vector(item.guest, start, r))
				std::fprintf(cases, " v%x", r), put_vector(item.guest, r);
		// What this translator did: the address or the exception, and the general registers, vectors and memory that are not at the fault
		// what they were before the instruction. The check that follows finds a change in anything else.
		std::fprintf(cases, "\t%s\t%s\t", item.access.c_str(), item.text.c_str());
		if (fault) {
			if (fault->result.reason == ExitReason::fault)
				std::fprintf(cases, "%s\t", fault->info == uint64_t(FaultKind::stack) ? "#SS" :
					fault->info == uint64_t(FaultKind::general_protection) ? "#GP" : "#");
			else
				std::fprintf(cases, "%llx\t", static_cast<unsigned long long>(fault->info - ground.base));
			for (unsigned r = 0; r < 16; ++r)
				if (fault->guest.gpr[r] != before.gpr[r])
					std::fprintf(cases, " g%x=%llx", r, static_cast<unsigned long long>(fault->guest.gpr[r]));
			for (unsigned r = 0; r < 16; ++r)
				if (!same_vector(fault->guest, before, r))
					std::fprintf(cases, " v%x=", r), put_vector(fault->guest, r);
			for (size_t i = 0; i < memory.size(); ++i)
				if (fault->memory[i] != memory[i])
					std::fprintf(cases, " m%zx=%02x", i, fault->memory[i]);
		}
		std::fprintf(cases, "\n");
	}

	Ground &ground;
	Report &report;
	const Accesses &accesses;
	std::FILE *cases = nullptr;
	uint64_t entry = 0;
	Guest start;
	Memory pattern;

public:
	// Of gs, and twice it of fs: with gs, whether an operand is aligned is not whether its address without the base is.
	static constexpr uint64_t segment_base = 0x12348;
};

struct Line {
	std::string text;
	std::vector<uint8_t> code;
	Instruction instruction;
};

// These access [rdi], and movs [rsi], without an operand that says so.
inline bool string_instruction(Mnemonic mnemonic)
{
	return mnemonic == Mnemonic::movs || mnemonic == Mnemonic::stos;
}
inline bool byte_mask_store(Mnemonic mnemonic)
{
	return mnemonic == Mnemonic::maskmovdqu || mnemonic == Mnemonic::vmaskmovdqu;
}

// Every opcode with [r9] for its memory operand, a gather's with XMM3 or YMM3 for the indices and XMM2 or YMM2 for the mask, and the
// string instructions, under every prefix and VEX field that makes another instruction. Most are no instruction.
inline void every_opcode(const std::function<void(std::vector<uint8_t>)> &take)
{
	const std::vector<std::vector<uint8_t>> prefixes = {{}, {0x66}, {0xf2}, {0xf3}, {0xf0}, {0x66, 0xf0}};
	const std::vector<std::vector<uint8_t>> maps = {{}, {0x0f}, {0x0f, 0x38}, {0x0f, 0x3a}};
	const std::vector<uint8_t> immediate = {5, 0, 0, 0};
	const auto join = [&](std::initializer_list<std::vector<uint8_t>> parts) {
		std::vector<uint8_t> code;
		for (const std::vector<uint8_t> &part : parts)
			code.insert(code.end(), part.begin(), part.end());
		take(code);
	};
	for (unsigned opcode = 0; opcode < 256; ++opcode) {
		const uint8_t byte = static_cast<uint8_t>(opcode);
		for (const auto &prefix : prefixes) {
			join({prefix, {byte}});
			join({prefix, {0x48, byte}});
			for (const uint8_t rex : {0x41, 0x49})
				for (const auto &map : maps)
					for (uint8_t reg = 0; reg < 8; ++reg)
						join({prefix, {rex}, map, {byte, static_cast<uint8_t>(reg << 3 | 1)}, immediate});
		}
		// maskmovdqu xmm0, xmm1
		join({{0x66, 0x0f, byte, 0xc1}});
		for (uint8_t map = 1; map < 4; ++map)
			for (uint8_t fields = 0; fields < 16; ++fields) {
				// W, vvvv for XMM2 or none, L and pp.
				const uint8_t two = static_cast<uint8_t>((fields & 8) << 4 | 13 << 3 | (fields & 7)), none = two | 0x78;
				for (const uint8_t third : {two, none})
					for (uint8_t reg = 0; reg < 8; ++reg)
						join({{0xc4, static_cast<uint8_t>(0xc0 | map), third, byte, static_cast<uint8_t>(reg << 3 | 1)}, immediate});
				join({{0xc4, static_cast<uint8_t>(0xc0 | map), two, byte, 0x0c, static_cast<uint8_t>(fields & 8 ? 0xd9 : 0x99)}, immediate});
				join({{0xc4, static_cast<uint8_t>(0xe0 | map), none, byte, 0xc1}});
			}
	}
}

// Up to most instructions of each shape, those that access memory at an address the test can choose: out of the corpus, and of every
// opcode for the shapes it lacks.
inline std::vector<Line> instructions(const char *corpus, size_t most)
{
	std::vector<Line> lines;
	std::map<std::string, size_t> shapes;
	const auto take = [&](Line item, size_t up_to) {
		const Instruction &instruction = item.instruction;
		if (instruction.mnemonic == Mnemonic::invalid || instruction.length != item.code.size() || !translates(instruction))
			return;
		switch (instruction.mnemonic) {
		// Stack and branches: stack_cases. The runtime itself reads and writes for xsave and xrstor.
		case Mnemonic::jmp: case Mnemonic::call: case Mnemonic::ret: case Mnemonic::push: case Mnemonic::pop:
			return;
		// These have no host code: none of them can fault on x86 either.
		case Mnemonic::nop: case Mnemonic::prefetch: case Mnemonic::prefetchw: case Mnemonic::prefetchwt1:
			return;
		default: break;
		}
		if (xsave_supported(instruction) || instruction.address_size != 8)
			return;
		// Nor has a rotation of 8 or 16 bits through carry all the way round, which x86 would fault on.
		if ((instruction.mnemonic == Mnemonic::rcl || instruction.mnemonic == Mnemonic::rcr) && instruction.operands[0].size < 4 &&
			instruction.operands[1].kind == OperandKind::imm && (instruction.operands[1].value & 31) % (8 * instruction.operands[0].size + 1) == 0)
			return;
		std::string shape = std::to_string(static_cast<unsigned>(instruction.mnemonic)) + (instruction.vex ? "v" : "") +
			(instruction.lock ? "l" : "") + (instruction.rep ? "r" : "") + std::to_string(instruction.vector_size);
		const bool string = string_instruction(instruction.mnemonic);
		if (string)
			shape += "," + std::to_string(instruction.operand_size);
		bool memory = string || byte_mask_store(instruction.mnemonic);
		for (const Operand &operand : instruction.operands) {
			shape += "," + std::to_string(static_cast<unsigned>(operand.kind)) + "." + std::to_string(operand.size);
			if (operand.kind == OperandKind::reg && operand.reg >= 16)
				shape += "h";
			if (operand.kind == OperandKind::mem && operand.size) {
				memory = true;
				shape += operand.rip_relative ? "p" : operand.index != no_register ? "i" : "";
				shape += operand.segment == Segment::fs || operand.segment == Segment::gs ? "s" : "";
			}
		}
		if (!memory || shapes[shape] >= up_to)
			return;
		++shapes[shape];
		lines.push_back(std::move(item));
	};
	std::ifstream in(corpus);
	for (std::string line; std::getline(in, line);) {
		const size_t first = line.find('\t'), second = line.find('\t', first + 1);
		if (line.empty() || line[0] == '#' || second == std::string::npos)
			continue;
		Line item;
		for (size_t i = 0; i + 1 < first; i += 2)
			item.code.push_back(static_cast<uint8_t>(std::stoul(line.substr(i, 2), nullptr, 16)));
		item.text = line.substr(second + 1);
		item.instruction = decode(item.code, 0);
		take(std::move(item), most);
	}
	if (lines.empty())
		return lines;
	every_opcode([&](std::vector<uint8_t> code) {
		Line item;
		item.instruction = decode(code, 0);
		// Without the immediate, or the bytes of one, that it does not take.
		if (item.instruction.length < code.size())
			code.resize(item.instruction.length);
		item.code = std::move(code);
		item.text = format_intel(item.instruction);
		take(std::move(item), 1);
	});
	return lines;
}

inline bool bit_test(Mnemonic mnemonic)
{
	return mnemonic == Mnemonic::bt || mnemonic == Mnemonic::bts || mnemonic == Mnemonic::btr || mnemonic == Mnemonic::btc;
}

// Those whose faults have another address in the operand than the first byte that faults, here or on x86.
inline bool elsewhere(Mnemonic mnemonic)
{
	return bit_test(mnemonic) || byte_mask_store(mnemonic) || mnemonic == Mnemonic::fnstenv || mnemonic == Mnemonic::fnsave ||
		mnemonic == Mnemonic::frstor;
}

// Puts the memory operand of an instruction that starts at address at target, through its registers or its displacement; false when
// it cannot.
inline bool aim(Line &item, Guest &guest, uint64_t address, uint64_t target)
{
	const Instruction &instruction = item.instruction;
	const auto memory = std::find_if(instruction.operands.begin(), instruction.operands.end(),
		[](const Operand &operand) { return operand.kind == OperandKind::mem; });
	const Mnemonic mnemonic = instruction.mnemonic;
	// A bit offset in a register moves the address: small enough not to.
	if (bit_test(mnemonic)) {
		const Operand &bit = instruction.operands[1];
		if (bit.kind == OperandKind::reg) {
			if (bit.reg == memory->base || bit.reg == memory->index)
				return false;
			guest.gpr[bit.reg] = 5;
		}
	}
	if (memory->segment == Segment::gs)
		target -= Checker::segment_base;
	else if (memory->segment == Segment::fs)
		target -= 2 * Checker::segment_base;
	if (memory->rip_relative) {
		// The displacement is the four bytes that change it alone.
		const int32_t displacement = static_cast<int32_t>(target - address - instruction.length);
		for (size_t at = item.code.size() - 4; at > 0; --at) {
			std::vector<uint8_t> code = item.code;
			std::memcpy(&code[at], &displacement, 4);
			const Instruction changed = decode(code, 0);
			bool alone = changed.mnemonic == mnemonic && changed.length == instruction.length;
			for (size_t i = 0; i < changed.operands.size(); ++i)
				alone &= changed.operands[i].value == (&instruction.operands[i] == &*memory ? displacement : instruction.operands[i].value);
			if (alone) {
				item.code = code;
				return true;
			}
		}
		return false;
	}
	uint64_t rest = target - static_cast<uint64_t>(memory->value);
	if (memory->vector_index) {
		// Elements next to each other, for indices of 4 and of 8 bytes.
		const bool wide = mnemonic == Mnemonic::vpgatherqd || mnemonic == Mnemonic::vpgatherqq || mnemonic == Mnemonic::vgatherqps ||
			mnemonic == Mnemonic::vgatherqpd;
		for (unsigned i = 0; i < 4; ++i)
			(i < 2 ? guest.xmm : guest.ymm_high)[memory->index][i % 2] = wide ? i : uint64_t(2 * i + 1) << 32 | (2 * i);
	} else if (memory->index != no_register) {
		if (memory->index == memory->base)
			return false;
		if (memory->base == no_register) {
			if (rest % memory->scale)
				return false;
			guest.gpr[memory->index] = rest / memory->scale;
			return true;
		}
		guest.gpr[memory->index] = 0xffffffffffffff30ull;
		rest += 0xd0 * uint64_t(memory->scale);
	}
	if (memory->base == no_register)
		return false;
	guest.gpr[memory->base] = rest;
	return true;
}

// A register the instruction does not use, for the code before it.
inline uint8_t unused_register(const Instruction &instruction)
{
	std::set<uint8_t> used = {rax, rcx, rdx, rbx, rsp, rsi, rdi};
	for (const Operand &operand : instruction.operands)
		for (const uint8_t reg : {operand.kind == OperandKind::reg ? operand.reg : uint8_t(rax), operand.base, operand.index})
			used.insert(reg);
	for (uint8_t reg = r8;; ++reg)
		if (!used.count(reg))
			return reg;
}

// The three beginnings a case may have: each loads from memory that is there, and they leave the carry flag in either of the forms the
// translator keeps it in, or x87 values behind.
inline std::vector<uint8_t> beginning(unsigned kind, uint8_t reg, uint64_t address, uint64_t data)
{
	std::vector<uint8_t> code;
	const auto rip = [&](std::initializer_list<uint8_t> opcode, uint64_t target) {
		code.insert(code.end(), opcode);
		Checker::append(code, target - (address + code.size() + 4));
	};
	const uint8_t low = reg & 7;
	// mov reg, [data + 32]
	rip({0x4c, 0x8b, static_cast<uint8_t>(0x05 | low << 3)}, data + 32);
	if (kind == 0)
		// add reg, reg: the double loaded has its top bits 0011, no carry; cmp reg, -1 a carry.
		code.insert(code.end(), {0x4d, 0x01, static_cast<uint8_t>(0xc0 | low << 3 | low)});
	else
		code.insert(code.end(), {0x49, 0x83, static_cast<uint8_t>(0xf8 | low), 0xff});
	if (kind == 2) {
		// fld qword [data + 32]; fmul qword [data + 40]; fadd st(0), st(1)
		rip({0xdd, 0x05}, data + 32);
		rip({0xdc, 0x0d}, data + 40);
		code.insert(code.end(), {0xd8, 0xc1});
	}
	return code;
}

inline void corpus_cases(Ground &ground, Checker &checker, Report &report, const std::vector<Line> &lines)
{
	const uint64_t boundary = ground.operands();
	size_t turn = 0;
	for (const Line &line : lines) {
		const Instruction &instruction = line.instruction;
		const Mnemonic mnemonic = instruction.mnemonic;
		if (string_instruction(mnemonic))
			continue;
		const bool x87 = x87_supported(instruction), byte_mask = byte_mask_store(mnemonic);
		const Operand &memory = *std::find_if(instruction.operands.begin(), instruction.operands.end() - 1,
			[](const Operand &operand) { return operand.kind == OperandKind::mem; });
		const uint64_t size = byte_mask ? 16 : memory.size;
		const bool gather = memory.vector_index != 0;
		const uint64_t elements = !gather ? 1 : mnemonic == Mnemonic::vpgatherqd || mnemonic == Mnemonic::vpgatherqq ||
			mnemonic == Mnemonic::vgatherqps || mnemonic == Mnemonic::vgatherqpd ? memory.vector_index / 8 : instruction.vector_size / size;
		const bool masked = gather || byte_mask || mnemonic == Mnemonic::vmaskmovps || mnemonic == Mnemonic::vmaskmovpd ||
			mnemonic == Mnemonic::vpmaskmovd || mnemonic == Mnemonic::vpmaskmovq;
		// An atomic across 16 bytes is the runtime's, which accesses memory itself.
		const bool atomic = locked_supported(instruction) || mnemonic == Mnemonic::cmpxchg16b;
		struct Place {
			const char *name;
			uint64_t target;
			std::vector<unsigned> pages;
			Protection protection;
			bool whole;
		};
		std::vector<Place> places = {
			{"unreadable", boundary + 64, {1}, Protection::none, true},
			{"read-only", boundary - 128, {0}, Protection::read, false},
		};
		if (!atomic) {
			places.push_back({"unreadable, not aligned", boundary - 199, {0}, Protection::none, true});
			places.push_back({"read-only, not aligned", boundary + 65, {1}, Protection::read, false});
			if ((size == 16 || size == 32) && !gather)
				places.push_back({"accessible, half its size from aligned", boundary + 64 + size / 2, {}, Protection::none, false});
			if (size > 1) {
				// How much of it lies before the boundary. The host may access it in parts: 80 bits as 8 and 2 bytes, 32 as 16 and 16.
				std::vector<uint64_t> parts = {gather ? elements / 2 * size : std::max<uint64_t>(size / 2 - (turn % 3 == 0 && size > 2), 1)};
				if (size == 10)
					parts.insert(parts.end(), {8, 9});
				else if (size == 32 && !gather)
					parts.push_back(17);
				for (const uint64_t part : parts) {
					places.push_back({"its end unreadable", boundary - part, {1}, Protection::none, true});
					places.push_back({"its start unreadable", boundary - part, {0}, Protection::none, true});
					places.push_back({"its end read-only", boundary - part, {1}, Protection::read, false});
				}
				places.push_back({"both its pages unreadable", boundary - parts.back(), {0, 1}, Protection::none, true});
				places.push_back({"both its pages read-only", boundary - parts.back(), {0, 1}, Protection::read, false});
			}
		}
		++report.shapes;
		for (const Place &place : places) {
			Checker::Case item;
			item.text = line.text + ", " + place.name;
			item.access = line.text.substr(0, line.text.find(' ', instruction.lock ? 5 : 0)) +
				(byte_mask ? "" : " " + std::to_string(&memory - instruction.operands.data()));
			item.guest = checker.initial();
			// 80 bits out of an empty register, which translated code leaves to the core.
			if (size == 10 && place.target == boundary - 9)
				item.guest.x87.ftw = 0;
			const uint8_t reg = unused_register(instruction);
			const unsigned kind = x87 ? turn % 3 : turn % 2;
			item.before = [&, kind, reg](uint64_t address) { return beginning(kind, reg, address, ground.data()); };
			// Checker::check places the code before it once alone, and then with it.
			const std::vector<uint8_t> before = item.before(ground.next());
			const uint64_t address = ground.next() + ((checker.ended(before).size() + 15) & ~size_t(15)) + before.size();
			Line aimed = line;
			if (byte_mask)
				item.guest.gpr[rdi] = place.target;
			else if (!aim(aimed, item.guest, address, place.target))
				continue;
			// Every element of a gather, or those the mask's random bits say.
			const bool all = gather && turn % 4;
			if (all)
				for (unsigned i = 0; i < 2; ++i)
					item.guest.xmm[instruction.operands[2].reg][i] = item.guest.ymm_high[instruction.operands[2].reg][i] = ~uint64_t(0);
			item.code = aimed.code;
			// Half the cases: cmp reg, reg, so that the flags the instruction sets are not read.
			if (turn / 2 % 2)
				item.after = {0x4d, 0x39, static_cast<uint8_t>(0xc0 | (reg & 7) << 3 | (reg & 7))};
			if (x87 && turn % 2)
				// fmul st(0), st(1); fadd st(0), st(0)
				item.after = {0xd8, 0xc9, 0xd8, 0xc0};
			for (const unsigned page : place.pages)
				item.pages.push_back({page, place.protection});
			// Where fewer accesses can fault than on x86: a bit test takes the byte that holds the bit, fldenv does not read the last
			// fields, and a shift by a CL of 0 does nothing.
			const bool across = place.target < boundary && place.target + size > boundary;
			const bool by_cl = instruction.operands[1].kind == OperandKind::reg && instruction.operands[1].reg == rcx &&
				instruction.operands[1].size == 1 && mnemonic >= Mnemonic::rol && mnemonic <= Mnemonic::sar;
			item.faults = place.whole && (!masked || all) && !(bit_test(mnemonic) && across) &&
				!(mnemonic == Mnemonic::fldenv && across) && !(by_cl && (item.guest.gpr[rcx] & 31) == 0);
			// fnstenv and fnsave leave what they stored before the store that faults, and store it again.
			item.partial = mnemonic == Mnemonic::fnstenv || mnemonic == Mnemonic::fnsave;
			item.operand = place.target;
			item.size = elements * size;
			if (mnemonic == Mnemonic::ldmxcsr) {
				// Without reserved bits, which raise #GP: raised_cases.
				item.next = place.target - (boundary - window);
				item.value = 0xbf95;
			}
			// The first of count bytes at from that are on a protected page, or 0.
			const auto blocked = [&ground, pages = place.pages](uint64_t from, uint64_t count) {
				for (const unsigned page : pages) {
					const uint64_t start = std::max(from, ground.page_at(page));
					if (start < std::min(from + count, ground.page_at(page) + ground.page))
						return start;
				}
				return uint64_t(0);
			};
			// The byte of a vector's element that holds its sign.
			const auto sign = [](Guest &guest, uint8_t vector, uint64_t end) -> uint8_t & {
				return reinterpret_cast<uint8_t *>(end <= 16 ? guest.xmm[vector] : guest.ymm_high[vector])[(end - 1) % 16];
			};
			if (masked && !byte_mask) {
				// Only the elements their mask selects are accessed.
				const uint64_t element = gather ? size : mnemonic == Mnemonic::vmaskmovps || mnemonic == Mnemonic::vpmaskmovd ? 4 : 8;
				for (uint64_t at = 0; at < item.size && !item.first; at += element)
					if (sign(item.guest, instruction.operands[gather ? 2 : 1].reg, at + element) & 0x80)
						item.first = blocked(place.target + at, element);
			} else if (!elsewhere(mnemonic))
				item.first = blocked(place.target, size);
			if (gather)
				// The elements up to the one on the page are in the destination, and their mask elements clear.
				item.progress = [=, &ground, to = instruction.operands[0].reg, mask = instruction.operands[2].reg](Guest &guest, Memory &bytes) {
					const auto element = [&](uint8_t vector, uint64_t i) {
						return reinterpret_cast<uint8_t *>(i * size < 16 ? guest.xmm[vector] : guest.ymm_high[vector]) + i * size % 16;
					};
					for (uint64_t i = 0; i < elements; ++i) {
						const uint64_t from = place.target + i * size;
						if (!(sign(guest, mask, (i + 1) * size) & 0x80))
							continue;
						if (blocked(from, size))
							return;
						std::memcpy(element(to, i), &bytes[from - (ground.operands() - window)], size);
						std::memset(element(mask, i), 0, size);
					}
				};
			checker.check(item);
			++turn;
		}
	}
	if (!report.progressed)
		report.fail("gathers", "none faulted");
}

// A second access through a register, for which the check of the first may stand, and one after an instruction that writes the register.
inline void aligned_cases(Ground &ground, Checker &checker, Report &report)
{
	using Code = std::vector<uint8_t>;
	struct Program {
		const char *text;
		// What follows a movaps xmm0, [r9], and the access after it: its operand, from R9 as it was, and its kind.
		Code between, code;
		uint64_t operand, size;
		const char *access = "movaps 1";
	};
	const Code again = {0x41, 0x0f, 0x28, 0x09}, wide = {0xc4, 0xc1, 0x7c, 0x28, 0x11};
	const std::vector<Program> programs = {
		{"movaps xmm1, [r9 + 8]", {}, {0x41, 0x0f, 0x28, 0x49, 0x08}, 8, 16},
		{"movaps xmm1, [r9 - 48]", {}, {0x41, 0x0f, 0x28, 0x49, 0xd0}, uint64_t(-48), 16},
		{"movaps [r9 + 16], xmm1", {}, {0x41, 0x0f, 0x29, 0x49, 0x10}, 16, 16, "movaps 0"},
		{"movaps [r9 + 17], xmm1", {}, {0x41, 0x0f, 0x29, 0x49, 0x11}, 17, 16, "movaps 0"},
		{"movaps xmm1, [r9 + r8]", {}, {0x43, 0x0f, 0x28, 0x0c, 0x01}, 8, 16},
		{"vmovaps ymm1, [r9 + 16]", {}, {0xc4, 0xc1, 0x7c, 0x28, 0x49, 0x10}, 16, 32, "vmovaps 1"},
		{"vmovaps ymm2, [r9]; movaps xmm1, [r9 + 48]", wide, {0x41, 0x0f, 0x28, 0x49, 0x30}, 48, 16},
		{"vmovaps ymm2, [r9]; vmovaps ymm1, [r9 + 48]", wide, {0xc4, 0xc1, 0x7c, 0x28, 0x49, 0x30}, 48, 32, "vmovaps 1"},
		{"add r9, 16; movaps xmm1, [r9]; vmovaps ymm1, [r9]", {0x49, 0x83, 0xc1, 0x10, 0x41, 0x0f, 0x28, 0x09},
			{0xc4, 0xc1, 0x7c, 0x28, 0x09}, 16, 32, "vmovaps 1"},
		{"mov r11, r8; movaps xmm1, [r9]", {0x4d, 0x89, 0xc3}, again, 0, 16},
		{"add r9, 8; movaps xmm1, [r9]", {0x49, 0x83, 0xc1, 0x08}, again, 8, 16},
		{"add r9, 16; movaps xmm1, [r9]", {0x49, 0x83, 0xc1, 0x10}, again, 16, 16},
		{"lea r9, [r9 + 8]; movaps xmm1, [r9]", {0x4d, 0x8d, 0x49, 0x08}, again, 8, 16},
		{"inc r9; movaps xmm1, [r9]", {0x49, 0xff, 0xc1}, again, 1, 16},
		{"xchg r9, r11; movaps xmm1, [r9]", {0x4d, 0x87, 0xd9}, again, 24, 16},
		{"movq r9, xmm4; movaps xmm1, [r9]", {0x66, 0x49, 0x0f, 0x7e, 0xe1}, again, 24, 16},
		// The index of the first byte of XMM2 that is in XMM3 goes to RCX: 5.
		{"mov rcx, r9; movaps xmm1, [rcx]; pcmpistri xmm3, xmm2, 0; movaps xmm1, [rcx]",
			{0x4c, 0x89, 0xc9, 0x0f, 0x28, 0x09, 0x66, 0x0f, 0x3a, 0x63, 0xda, 0x00}, {0x0f, 0x28, 0x09}, 5, 16},
	};
	const size_t refused = report.refused;
	for (const Program &program : programs) {
		++report.shapes;
		Checker::Case item;
		const uint64_t start = ground.operands() + 64;
		item.text = std::string("movaps xmm0, [r9]; ") + program.text;
		item.access = program.access;
		item.guest = checker.initial();
		item.guest.gpr[r9] = start;
		item.guest.gpr[r8] = 8;
		item.guest.gpr[r11] = start + 24;
		item.guest.xmm[4][0] = start + 24;
		item.guest.xmm[2][0] = 0x0807060504030201;
		item.guest.xmm[3][0] = item.guest.xmm[3][1] = 0x0606060606060606;
		item.before = [&](uint64_t address) {
			Code code = beginning(0, r10, address, ground.data());
			code.insert(code.end(), {0x41, 0x0f, 0x28, 0x01});
			code.insert(code.end(), program.between.begin(), program.between.end());
			return code;
		};
		item.code = program.code;
		item.operand = start + program.operand;
		item.size = program.size;
		checker.check(item);
	}
	if (report.refused == refused)
		report.fail("operands after others", "none raised #GP");
}

// The first address that is not canonical, whose bits 63 to 47 are not all the same, and the first above them that is again.
constexpr uint64_t canonical_end = 0x0000800000000000, canonical_again = 0xffff800000000000;

// What instructions raise whatever the pages allow: #GP or #SS for an operand at an address that is not canonical, #GP for reserved bits
// in MXCSR.
inline void raised_cases(Ground &ground, Checker &checker, Report &report, const std::vector<Line> &lines, bool writing)
{
	const size_t refused = report.refused;
	std::vector<std::pair<const char *, uint64_t>> places = {{"at the start", canonical_end + 64}, {"at the end", canonical_again - 512}};
	if (writing || !ground.top_byte_ignored)
		places.push_back({"in the top byte", uint64_t(1) << 56 | (ground.operands() + 64)});
	unsigned turn = 0;
	const auto check = [&](Line line, const std::string &text, const std::string &access, uint64_t target, uint64_t first = 0,
		std::optional<uint64_t> value = std::nullopt) {
		const Instruction &instruction = line.instruction;
		const uint8_t reg = unused_register(instruction);
		Checker::Case item;
		item.text = text;
		item.access = access;
		item.guest = checker.initial();
		item.guest.gpr[rcx] = 1;
		item.before = [&, kind = turn++ % 3](uint64_t address) { return beginning(kind, reg, address, ground.data()); };
		if (byte_mask_store(instruction.mnemonic))
			item.guest.gpr[rdi] = target;
		else if (!aim(line, item.guest, 0, target))
			return;
		// Every element of what has a mask.
		for (const Operand &operand : instruction.operands)
			if (operand.kind == OperandKind::reg && operand.reg < 16 &&
				(instruction.mnemonic >= Mnemonic::vmaskmovps || byte_mask_store(instruction.mnemonic)))
				for (unsigned i = 0; i < 2; ++i)
					item.guest.xmm[operand.reg][i] = item.guest.ymm_high[operand.reg][i] = ~uint64_t(0);
		item.code = line.code;
		item.first = first;
		if (instruction.mnemonic == Mnemonic::ldmxcsr) {
			// Where a canonical operand is: reserved bits only if the case is about them.
			item.next = window + 64;
			item.value = value.value_or(0xbf95);
		}
		// fnstenv and fnsave: as in corpus_cases.
		item.partial = instruction.mnemonic == Mnemonic::fnstenv || instruction.mnemonic == Mnemonic::fnsave;
		checker.check_raised(item);
	};
	const auto line = [](std::vector<uint8_t> code) {
		Line item;
		item.instruction = decode(code, 0);
		item.text = format_intel(item.instruction);
		item.code = std::move(code);
		return item;
	};

	for (const Line &item : lines) {
		if (string_instruction(item.instruction.mnemonic))
			continue;
		const Operand &memory = *std::find_if(item.instruction.operands.begin(), item.instruction.operands.end() - 1,
			[](const Operand &operand) { return operand.kind == OperandKind::mem; });
		if (memory.rip_relative)
			continue;
		static constexpr const char *names[] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
			"r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15"};
		static constexpr const char *segments[] = {"", "es:", "cs:", "ss:", "ds:", "fs:", "gs:"};
		// Which exception it is depends on the operand's registers, not on the instruction.
		const std::string access = std::string("not canonical, ") + segments[static_cast<unsigned>(memory.segment)] +
			(byte_mask_store(item.instruction.mnemonic) ? "rdi" : memory.base < 16 ? names[memory.base] : "no base");
		for (const auto &[name, target] : places)
			check(item, item.text + ", not canonical " + name, access, target);
	}
	// mov rax, [base + 64] with every base, under each prefix.
	for (const uint8_t prefix : {0x00, 0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65})
		for (uint8_t base = 0; base < 16; ++base) {
			std::vector<uint8_t> code = {prefix, static_cast<uint8_t>(0x48 | base >> 3), 0x8b, static_cast<uint8_t>(0x40 | (base & 7))};
			if ((base & 7) == 4)
				code.push_back(0x24);
			code.push_back(64);
			if (!prefix)
				code.erase(code.begin());
			++report.shapes;
			const std::string text = (prefix ? "prefix " + number(prefix) + ", " : "") + "mov rax, [base " + std::to_string(base) +
				"], not canonical";
			check(line(code), text, text, places[base % places.size()].second);
		}

	// Its start alone, or an address that is canonical and nobody's: a page fault, at first.
	struct Program {
		const char *text;
		std::vector<uint8_t> code;
		uint64_t target, first = 0;
	};
	const std::vector<Program> programs = {
		{"movaps xmm0, [rbp], not canonical nor aligned", {0x0f, 0x28, 0x45, 0x00}, canonical_end + 8},
		{"mov rax, [r9], its start not canonical", {0x49, 0x8b, 0x01}, canonical_again - 4},
		{"mov rax, [r9], canonical up to its end", {0x49, 0x8b, 0x01}, canonical_end - 8, canonical_end - 8},
		{"mov [r9], rax, canonical up to its end", {0x49, 0x89, 0x01}, canonical_end - 8, canonical_end - 8},
		{"mov rax, [rbp], canonical up to its end", {0x48, 0x8b, 0x45, 0x00}, canonical_end - 8, canonical_end - 8},
		{"mov rax, [r9], canonical above", {0x49, 0x8b, 0x01}, canonical_again, canonical_again},
		{"mov [r9], rax, canonical above", {0x49, 0x89, 0x01}, canonical_again + 0x1234560, canonical_again + 0x1234560},
		{"mov rax, [r9], the last address", {0x49, 0x8b, 0x01}, uint64_t(-8), uint64_t(-8)},
	};
	for (const Program &program : programs) {
		++report.shapes;
		check(line(program.code), program.text, program.text, program.target, program.first);
	}
	for (unsigned bit = 16; bit < 32; ++bit)
		for (const bool vex : {false, true}) {
			++report.shapes;
			const std::string text = std::string(vex ? "vldmxcsr" : "ldmxcsr") + " with bit " + std::to_string(bit);
			check(line(vex ? std::vector<uint8_t>{0xc4, 0xc1, 0x78, 0xae, 0x11} : std::vector<uint8_t>{0x41, 0x0f, 0xae, 0x11}), text, text,
				ground.operands() + 64, 0, uint64_t(0xbf95 | 1u << bit));
		}
	if (report.refused == refused)
		report.fail("exceptions", "none raised");
}

// stos and movs, with and without rep: the first element on the page, or the third half on it after two that are not.
inline void string_cases(Ground &ground, Checker &checker, Report &report, const std::vector<Line> &lines)
{
	const size_t progressed = report.progressed;
	for (const Line &line : lines) {
		const Instruction &instruction = line.instruction;
		if (!string_instruction(instruction.mnemonic))
			continue;
		++report.shapes;
		const uint64_t size = instruction.operand_size, boundary = ground.operands();
		const bool copies = instruction.mnemonic == Mnemonic::movs;
		for (unsigned turn = 0; turn < 32; ++turn) {
			const bool source = turn & 1, backward = turn & 2, later = turn & 4;
			const Protection protection = turn & 8 ? Protection::read : Protection::none;
			if (source && !copies)
				continue;
			const uint64_t target = backward ? boundary - 64 + (later ? 64 + 2 * size - size / 2 : 0) :
				boundary + 64 - (later ? 64 + 2 * size + size / 2 : 0);
			const unsigned page = backward ? 0 : 1;
			Checker::Case item;
			item.text = line.text + (source ? ", the source " : ", the destination ") +
				(protection == Protection::none ? "unreadable" : "read-only") + (later ? " after two elements" : "") + (backward ? ", backward" : "");
			item.access = item.text;
			item.guest = checker.initial();
			item.before = [&, kind = turn / 16](uint64_t address) { return beginning(kind, r10, address, ground.data()); };
			item.code = line.code;
			item.guest.gpr[rdi] = source ? ground.stacks() + 64 : target;
			item.guest.gpr[rsi] = source ? target : ground.stacks() + 64;
			item.guest.gpr[rcx] = 5;
			item.guest.direction = backward;
			item.pages = {{page, protection}};
			item.faults = protection == Protection::none && (instruction.rep || !later);
			item.progress = [=, &ground](Guest &guest, Memory &bytes) {
				const auto byte = [&](uint64_t address) -> uint8_t & {
					const uint64_t at = address - (ground.operands() - window);
					return bytes[at < 2 * window ? at : 2 * window + address - (ground.stacks() - window)];
				};
				const auto blocked = [&](uint64_t address) {
					return address - ground.page_at(page) < ground.page || address + size - 1 - ground.page_at(page) < ground.page;
				};
				for (; instruction.rep && !blocked(guest.gpr[source ? rsi : rdi]); --guest.gpr[rcx]) {
					for (uint64_t i = 0; i < size; ++i)
						byte(guest.gpr[rdi] + i) = copies ? byte(guest.gpr[rsi] + i) : static_cast<uint8_t>(guest.gpr[rax] >> 8 * i);
					guest.gpr[rdi] += backward ? -size : size;
					if (copies)
						guest.gpr[rsi] += backward ? -size : size;
				}
			};
			checker.check(item);
		}
		for (const bool source : {false, true}) {
			if (source && !copies)
				continue;
			Checker::Case item;
			item.text = item.access = line.text + (source ? ", the source" : ", the destination") + " not canonical";
			item.guest = checker.initial();
			item.before = [&](uint64_t address) { return beginning(source, r10, address, ground.data()); };
			item.code = line.code;
			item.guest.gpr[rdi] = source ? ground.stacks() + 64 : canonical_end + 64;
			item.guest.gpr[rsi] = source ? canonical_end + 64 : ground.stacks() + 64;
			item.guest.gpr[rcx] = 5;
			checker.check_raised(item);
		}
	}
	if (report.progressed == progressed)
		report.fail("string instructions", "none faulted");
}

// What pushes, pops and branches through memory: the stack and the operand (at R9) fault apart from each other.
inline void stack_cases(Ground &ground, Checker &checker, Report &report)
{
	struct Program {
		const char *text;
		std::vector<uint8_t> code;
		// What it reads or writes at RSP, from RSP on, and whether it takes the operand at R9.
		int first, last;
		bool operand;
		// Where the address of what follows it is read from: the stack, the operand or nowhere.
		enum { nothing, stack, memory } next = nothing;
	};
	const std::vector<Program> programs = {
		{"push rax", {0x50}, -8, 0, false},
		{"push r9", {0x41, 0x51}, -8, 0, false},
		{"push rsp", {0x54}, -8, 0, false},
		{"push 5", {0x6a, 0x05}, -8, 0, false},
		{"push qword ptr [r9]", {0x41, 0xff, 0x31}, -8, 0, true},
		{"push qword ptr [rsp + 8]", {0xff, 0x74, 0x24, 0x08}, -8, 16, false},
		{"pushfq", {0x9c}, -8, 0, false},
		{"pop rax", {0x58}, 0, 8, false},
		{"pop rsp", {0x5c}, 0, 8, false},
		{"pop qword ptr [r9]", {0x41, 0x8f, 0x01}, 0, 8, true},
		{"pop qword ptr [rsp + 8]", {0x8f, 0x44, 0x24, 0x08}, 0, 24, false},
		{"popfq", {0x9d}, 0, 8, false},
		{"leave", {0xc9}, 0, 8, false},
		{"call", {0xe8, 0, 0, 0, 0}, -8, 0, false},
		{"call qword ptr [r9]", {0x41, 0xff, 0x11}, -8, 0, true, Program::memory},
		{"jmp qword ptr [r9]", {0x41, 0xff, 0x21}, 0, 0, true, Program::memory},
		{"ret", {0xc3}, 0, 8, false, Program::stack},
		{"ret 8", {0xc2, 0x08, 0x00}, 0, 8, false, Program::stack},
	};
	for (const Program &program : programs) {
		++report.shapes;
		const auto run = [&](const std::string &where, uint64_t stack, uint64_t operand, std::vector<std::pair<unsigned, Protection>> pages,
			bool faults) {
			for (unsigned kind = 0; kind < 3; ++kind) {
				Checker::Case item;
				item.text = item.access = program.text + where;
				item.before = [&, kind](uint64_t address) { return beginning(kind, r10, address, ground.data()); };
				item.code = program.code;
				item.guest = checker.initial();
				item.guest.gpr[rsp] = item.guest.gpr[rbp] = stack;
				if (program.text == std::string("leave"))
					item.guest.gpr[rsp] = stack + 256;
				item.guest.gpr[r9] = operand;
				item.pages = pages;
				item.faults = faults;
				if (program.next == Program::stack)
					item.next = 2 * window + stack - (ground.stacks() - window);
				else if (program.next == Program::memory)
					item.next = operand - (ground.operands() - window);
				checker.check(item);
			}
		};
		const uint64_t middle = ground.stacks(), operand = ground.operands();
		const auto raise = [&](const std::string &where, uint64_t stack, uint64_t from, uint64_t first = 0) {
			Checker::Case item;
			item.text = item.access = program.text + where;
			item.before = [&](uint64_t address) { return beginning(0, r10, address, ground.data()); };
			item.code = program.code;
			item.guest = checker.initial();
			item.guest.gpr[rsp] = item.guest.gpr[rbp] = stack;
			if (program.text == std::string("leave"))
				item.guest.gpr[rsp] = middle + 256;
			item.guest.gpr[r9] = from;
			item.first = first;
			checker.check_raised(item);
		};
		if (program.first != program.last) {
			raise(", the stack not canonical", canonical_end + 128, operand + 64);
			// push [rsp + 8] reads its operand first.
			raise(", the stack the last canonical one", canonical_end - static_cast<uint64_t>(program.last), operand + 64,
				canonical_end - (program.first < 0 ? 8 : static_cast<uint64_t>(program.last)));
		}
		if (program.operand)
			raise(", the operand not canonical", middle + 128, canonical_end + 64);
		if (program.operand && program.first != program.last)
			raise(", the stack and the operand not canonical", canonical_end + 128, canonical_end + 64);
		if (program.first != program.last)
			for (const Protection protection : {Protection::none, Protection::read}) {
				const std::string how = protection == Protection::none ? ", the stack unreadable" : ", the stack read-only";
				const bool none = protection == Protection::none;
				run(how, middle - 128, operand - 64, {{2, protection}}, none);
				run(how + ", not aligned", middle + 133, operand + 61, {{3, protection}}, none);
				run(how + " at its end", middle - static_cast<uint64_t>(program.last) + 4, operand + 64, {{3, protection}}, none);
				run(how + " at its start", middle - static_cast<uint64_t>(program.first) - 4, operand + 64, {{2, protection}}, none);
			}
		if (!program.operand)
			continue;
		for (const Protection protection : {Protection::none, Protection::read}) {
			const std::string how = protection == Protection::none ? ", the operand unreadable" : ", the operand read-only";
			const bool none = protection == Protection::none;
			run(how, middle + 128, operand - 64, {{0, protection}}, none);
			run(how + ", not aligned", middle + 128, operand + 61, {{1, protection}}, none);
			run(how + " at its end", middle + 128, operand - 3, {{1, protection}}, none);
			run(how + ", the stack too", middle + 128, operand + 64, {{1, protection}, {3, protection}}, none);
		}
	}
}

// Whether every word of some blocks of several instructions belongs to one of them, and a block's last words, when it ends without a
// branch, to the address after it.
inline void check_origins(const std::vector<Line> &lines, const TranslatorOptions &options, Report &report)
{
	std::mt19937_64 random(20261225);
	TranslationStats stats;
	constexpr uint64_t address = 0x140001000;
	for (unsigned block = 0; block < 1000; ++block) {
		std::vector<uint8_t> code;
		std::set<uint32_t> starts;
		const size_t count = 1 + random() % 12;
		for (size_t i = 0; i < count; ++i) {
			const std::vector<uint8_t> &bytes = lines[random() % lines.size()].code;
			starts.insert(static_cast<uint32_t>(code.size()));
			code.insert(code.end(), bytes.begin(), bytes.end());
		}
		const bool branch = block % 2;
		if (branch)
			starts.insert(static_cast<uint32_t>(code.size()));
		code.push_back(0xc3);
		if (!branch)
			code.back() = 0x06;
		const TranslatedBlock translated = translate_block(code, address, options, stats);
		++report.runs;
		const std::string name = "block " + std::to_string(block);
		if (!origins_cover(translated.origins, static_cast<uint32_t>(translated.code.size()), translated.guest_size)) {
			report.fail(name, "its origins do not cover its words");
			continue;
		}
		if (!branch)
			starts.insert(translated.guest_size);
		std::set<uint32_t> found;
		for (uint32_t word = 0; word <= translated.code.size(); ++word) {
			const auto origin = find_origin(translated.origins, word);
			if (origin.has_value() != (word < translated.code.size()) || (origin && !starts.count(origin->guest))) {
				report.fail(name, "word " + std::to_string(word) + " belongs to " + (origin ? number(origin->guest) : "nothing"));
				break;
			}
			if (origin)
				found.insert(origin->guest);
		}
		for (const uint32_t start : starts)
			if (!found.count(start))
				report.fail(name, "no word belongs to its instruction at " + number(start) + ", " +
					format_intel(decode(std::span(code).subspan(start), 0)));
	}
}

// A store that drops the translation it is in, as one to its own code does, and a load after it in the same block that faults.
inline void check_dropped(Ground &ground, Checker &checker, Report &report)
{
	Runtime &runtime = ground.runtime;
	// mov [r9], rax; mov rbx, [r8]
	const std::vector<uint8_t> code = checker.ended({0x49, 0x89, 0x01, 0x49, 0x8b, 0x18});
	const uint64_t address = ground.add(code);
	Guest guest = checker.initial();
	guest.gpr[r9] = ground.operands() + 64;
	guest.gpr[r8] = ground.stacks() + 64;
	ground.protect(ground.page_at(1), Protection::none);
	ground.protect(ground.page_at(3), Protection::none);
	ground.before_fault = [&](HostRegisters &, uint64_t at) {
		if (at != guest.gpr[r9])
			return false;
		runtime.code_written(address);
		ground.protect(ground.page_at(1), Protection::read_write);
		return true;
	};
	const Outcome outcome = checker.run(address, guest);
	ground.before_fault = nullptr;
	ground.protect(ground.page_at(3), Protection::read_write);
	++report.runs;
	if (runtime.translated_code(address))
		report.fail("a dropped block", "the store did not drop it");
	if (outcome.result.reason != ExitReason::memory_fault || outcome.result.value != address + 3 || outcome.result.write)
		report.fail("a dropped block", "it ended with exit " + std::to_string(static_cast<unsigned>(outcome.result.reason)) + " at " +
			number(outcome.result.value) + ", not with a read at the load, " + number(address + 3));
	else if (const std::string problem = difference(outcome.guest, guest, true); !problem.empty())
		report.fail("a dropped block", "at the fault " + problem);
}

// Code of the runtime's own is no translation of an x64 instruction.
inline void check_other_code(Ground &ground, Report &report)
{
	Runtime &runtime = ground.runtime;
	const uint64_t trampoline = ground.thread.state().exit_trampoline, gate = ground.thread.state().x87_gate;
	for (const uint64_t host : {trampoline, gate, uint64_t(0), ground.data()}) {
		++report.runs;
		HostRegisters registers;
		registers.pc = host;
		if (runtime.guest_instruction(host) || ground.thread.leave_at_fault(registers, 0, false) || registers.pc != host)
			report.fail("code of the runtime", "at " + number(host) + " belongs to an x64 instruction");
	}
}

}

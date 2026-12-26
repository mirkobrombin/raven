// What the signals of the Linux kernel say of a processor's fault, with the processor's own account of it and without.
#include "linux_fault.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

using raven::FaultAccess;
using raven::FaultKind;

static constexpr uint64_t code_at = 0x401000, data_at = 0x500000;

static void check(bool condition, const std::string &message)
{
	if (!condition)
		throw std::runtime_error(message);
}

struct Stop {
	std::vector<uint8_t> code{};
	int signal = SIGSEGV, reason = SEGV_MAPERR;
	uint64_t address = 0;
	user_regs_struct registers{};
	bool wide = true;
	std::optional<raven::ProcessorTrap> trap{};
	std::vector<uint8_t> data{};
	uint16_t vector_state = 0x1f80;

	raven::ProcessorFault fault() const
	{
		siginfo_t information{};
		information.si_code = reason;
		information.si_addr = reinterpret_cast<void *>(address);
		auto at = registers;
		at.rip = code_at;
		const auto read = [this](uint64_t from, size_t size) {
			for (const auto &[base, bytes] : {std::pair{code_at, &code}, std::pair{data_at, &data}})
				if (from >= base && from < base + bytes->size()) {
					const auto first = bytes->begin() + std::ptrdiff_t(from - base);
					return std::vector<uint8_t>(first, first + std::ptrdiff_t(std::min(size, size_t(bytes->end() - first))));
				}
			return std::vector<uint8_t>();
		};
		const auto state = [this] {
			std::vector<uint8_t> area(512);
			area[0] = 0x7b, area[1] = 3, area[2] = 0x24;
			area[24] = uint8_t(vector_state), area[25] = uint8_t(vector_state >> 8);
			return area;
		};
		return raven::linux_processor_fault({signal, information, at, wide, trap, read, state});
	}
};

static void accesses()
{
	Stop stop{.code = {0x8b, 0x01}, .address = 0x10};
	stop.trap = raven::ProcessorTrap{14, 6};
	check(stop.fault().access == FaultAccess::write && !stop.fault().mapped, "the processor's write");
	stop.trap = raven::ProcessorTrap{14, 0x15};
	check(stop.fault().access == FaultAccess::execute, "the processor's instruction fetch");
	stop.trap.reset();
	const std::pair<std::vector<uint8_t>, FaultAccess> known[] = {
		{{0x8b, 0x01}, FaultAccess::read}, {{0x89, 0x01}, FaultAccess::write}, {{0x48, 0xc7, 0x05, 0, 0, 0, 0, 1, 0, 0, 0}, FaultAccess::write},
		{{0x66, 0x0f, 0x7f, 0x01}, FaultAccess::write}, {{0xf3, 0x0f, 0x7e, 0x01}, FaultAccess::read}, {{0x66, 0x0f, 0x7e, 0x01}, FaultAccess::write},
		{{0xc5, 0xfd, 0x7f, 0x01}, FaultAccess::write}, {{0xc5, 0xfd, 0x6f, 0x01}, FaultAccess::read}, {{0x01, 0x01}, FaultAccess::read},
		{{0xc4, 0xe2, 0x7d, 0x2e, 0x01}, FaultAccess::write}, {{0x0f, 0x94, 0x01}, FaultAccess::write}, {{0x50}, FaultAccess::write}};
	for (const auto &[code, access] : known) {
		stop.code = code;
		check(stop.fault().access == access, "the access of opcode " + std::to_string(code.front()) + " " + std::to_string(code.size()));
	}
	// Where the page is there and can be read, only a write is refused.
	Stop refused{.code = {0x01, 0x01}, .reason = SEGV_ACCERR, .address = data_at, .data = {1, 2}};
	check(refused.fault().access == FaultAccess::write && refused.fault().mapped, "a write to a read-only page");
	Stop fetched{.reason = SEGV_ACCERR, .address = code_at};
	check(fetched.fault().access == FaultAccess::execute, "a jump to a page that does not execute");
}

static void divisions()
{
	const auto kind = [](Stop stop) {
		stop.signal = SIGFPE;
		stop.reason = FPE_INTDIV;
		return stop.fault().kind;
	};
	user_regs_struct registers{};
	registers.rcx = 0xff00, registers.r9 = uint64_t(1) << 40, registers.rbx = data_at - 0x20, registers.rsi = 4;
	check(kind({.code = {0xf7, 0xf9}, .registers = registers}) == FaultKind::divide_overflow, "idiv ecx");
	check(kind({.code = {0xf6, 0xf1}, .registers = registers}) == FaultKind::divide_by_zero, "div cl");
	check(kind({.code = {0xf6, 0xf5}, .registers = registers}) == FaultKind::divide_overflow, "div ch");
	check(kind({.code = {0x41, 0xf7, 0xf1}, .registers = registers}) == FaultKind::divide_by_zero, "div r9d");
	check(kind({.code = {0x49, 0xf7, 0xf1}, .registers = registers}) == FaultKind::divide_overflow, "div r9");
	// div word ptr [rbx + rsi * 8 + 2]
	Stop indexed{.code = {0x66, 0xf7, 0x74, 0xf3, 0x02}, .registers = registers, .data = {1, 1, 0, 0, 1}};
	check(kind(indexed) == FaultKind::divide_by_zero, "a word divisor at an indexed address");
	indexed.data[3] = 1;
	check(kind(indexed) == FaultKind::divide_overflow, "a word divisor of 256 at an indexed address");
	// div dword ptr [rip + 0xfeffa], and the same bytes in 32-bit code, where they name the address itself.
	Stop relative{.code = {0xf7, 0x35, 0xfa, 0xef, 0x0f, 0}, .registers = registers, .data = {5, 0, 0, 0}};
	check(kind(relative) == FaultKind::divide_overflow, "a divisor relative to the instruction");
	relative.wide = false;
	check(kind(relative) == FaultKind::divide_by_zero, "a divisor at an absolute address");
	check(kind({.code = {0xd4, 0}, .wide = false}) == FaultKind::divide_by_zero, "aam 0");
}

static void others()
{
	const auto refused = [](std::vector<uint8_t> code) {
		Stop stop{.code = std::move(code), .reason = SI_KERNEL};
		stop.registers.rcx = 9;
		return stop.fault();
	};
	check(refused({0xcd, 0x29}).kind == FaultKind::fast_fail && refused({0xcd, 0x29}).fast_fail_code == 9, "int 0x29");
	check(refused({0x66, 0xed}).kind == FaultKind::privileged_instruction && refused({0x0f, 0x30}).kind == FaultKind::privileged_instruction,
		"instructions of the kernel");
	check(refused({0x0f, 0x28, 0x01}).kind == FaultKind::protection, "a misaligned vector operand");
	const auto trapped = Stop{.code = {0x90}, .signal = SIGTRAP, .reason = TRAP_TRACE}.fault();
	check(trapped.kind == FaultKind::single_step && trapped.instruction == code_at, "a single step");
	Stop floating{.signal = SIGFPE, .reason = FPE_FLTDIV};
	check(floating.fault().kind == FaultKind::x87 && floating.fault().x87_status == 0x24 && floating.fault().mxcsr == 0x1f80, "an x87 exception");
	floating.trap = raven::ProcessorTrap{19, 0};
	check(floating.fault().kind == FaultKind::sse, "an SSE exception");
	// Without the processor's number, a division by zero unmasked in both units.
	floating.trap.reset();
	floating.vector_state = 0x1d84;
	floating.code = {0xf3, 0x0f, 0x5e, 0xc1};
	check(floating.fault().kind == FaultKind::sse, "a vector division beside a waiting x87 exception");
	floating.code = {0x9b};
	check(floating.fault().kind == FaultKind::x87, "fwait beside the flags of a vector division");
	check(Stop{.signal = SIGBUS, .reason = SI_KERNEL}.fault().kind == FaultKind::protection, "a stack address that is not canonical");
}

int main()
{
	try {
		accesses();
		divisions();
		others();
		std::cout << "The kernel's signals name the processor's faults\n";
		return 0;
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}

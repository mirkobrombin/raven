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
		const auto state = [] {
			std::vector<uint8_t> area(512);
			area[0] = 0x7b, area[1] = 3, area[2] = 0x24;
			area[24] = 0x80, area[25] = 0x1f;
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


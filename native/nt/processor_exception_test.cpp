// The exceptions Windows raises for the faults of a processor, whichever backend reports them.
#include "processor_exception.h"

#include <iostream>
#include <stdexcept>

using raven::FaultAccess;
using raven::FaultKind;

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

static uint32_t status(const raven::ProcessorFault &fault, bool wide = true)
{
	return raven::processor_exception(fault, wide, {}).status;
}

static void pages()
{
	raven::ProcessorFault fault{.kind = FaultKind::page, .instruction = 0x1000, .address = 0x5000, .access = FaultAccess::write};
	uint64_t asked = 0;
	const auto guarded = [&](uint64_t address) { asked = address; return true; };
	auto raised = raven::processor_exception(fault, true, guarded);
	check(raised.status == 0xc0000005U && raised.parameters == std::vector<uint64_t>{1, 0x5000} && raised.address == 0x1000 && !asked,
		"a write where no page is mapped");
	fault.mapped = true;
	raised = raven::processor_exception(fault, true, guarded);
	check(raised.status == 0x80000001U && raised.parameters == std::vector<uint64_t>{1, 0x5000} && asked == 0x5000, "a write to a guard page");
	fault.access = FaultAccess::execute;
	raised = raven::processor_exception(fault, true, [](uint64_t) { return false; });
	check(raised.status == 0xc0000005U && raised.parameters.front() == 8, "a jump to a page that does not execute");
	fault.kind = FaultKind::in_page;
	raised = raven::processor_exception(fault, true, {});
	check(raised.status == 0xc0000006U && raised.parameters.size() == 3, "a page its file cannot serve");
	fault.kind = FaultKind::protection;
	check(raven::processor_exception(fault, true, {}).parameters.back() == ~uint64_t(0) &&
		raven::processor_exception(fault, false, {}).parameters.back() == 0xffffffffU, "an address the processor does not name");
}

static void floats()
{
	// The control word masks what the status word flags: only the unmasked flag names the exception.
	raven::ProcessorFault fault{.kind = FaultKind::x87, .x87_control = 0x37b, .x87_status = 0x25};
	check(status(fault) == 0xc000008eU, "a masked x87 flag named the exception");
	fault.x87_control = 0x37e;
	check(status(fault) == 0xc0000090U, "an invalid x87 operation");
	fault.x87_status = 0x41;
	check(status(fault) == 0xc0000092U, "an x87 stack fault");
	raven::ProcessorFault vector{.kind = FaultKind::sse, .mxcsr = (0x1f80 & ~(1U << 9)) | 0x24};
	const auto raised = raven::processor_exception(vector, true, {});
	check(raised.status == 0xc000008eU && raised.parameters == std::vector<uint64_t>{0, vector.mxcsr}, "an SSE division by zero");
	check(status(vector, false) == 0xc00002b5U, "an SSE division by zero in a 32-bit program");
	vector.mxcsr = (0x1f80 & ~(1U << 10)) | 0x28;
	check(status(vector) == 0xc0000091U && status(vector, false) == 0xc00002b4U, "an SSE overflow");
}

int main()
{
	try {
		pages();
		floats();
		check(status({.kind = FaultKind::divide_by_zero}) == 0xc0000094U && status({.kind = FaultKind::divide_overflow}) == 0xc0000095U,
			"a division");
		check(status({.kind = FaultKind::privileged_instruction}) == 0xc0000096U && status({.kind = FaultKind::illegal_instruction}) == 0xc000001dU,
			"an instruction the program may not run");
		check(status({.kind = FaultKind::breakpoint}) == 0x80000003U && status({.kind = FaultKind::single_step}) == 0x80000004U &&
			status({.kind = FaultKind::misaligned}) == 0x80000002U, "a trap");
		const auto failed = raven::processor_exception({.kind = FaultKind::fast_fail, .fast_fail_code = 7}, true, {});
		check(failed.status == 0xc0000409U && failed.parameters == std::vector<uint64_t>{7}, "a fast fail");
		std::cout << "Processor faults raise the exceptions Windows raises\n";
		return 0;
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}

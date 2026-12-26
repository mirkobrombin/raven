#include "processor_exception.h"

namespace raven {

namespace {

// The unmasked exceptions of an x87 status word or MXCSR, whose lowest six bits raise them in this order.
uint32_t float_status(uint32_t raised, bool stack)
{
	if (raised & 0x01)
		return stack ? 0xc0000092U : 0xc0000090U;
	if (raised & 0x02)
		return 0xc000008dU;
	if (raised & 0x04)
		return 0xc000008eU;
	if (raised & 0x08)
		return 0xc0000091U;
	if (raised & 0x10)
		return 0xc0000093U;
	return raised & 0x20 ? 0xc000008fU : 0xc0000090U;
}

}

ProcessorException processor_exception(const ProcessorFault &fault, bool wide, const std::function<bool(uint64_t)> &take_guard)
{
	const auto access = uint64_t(fault.access);
	switch (fault.kind) {
	case FaultKind::page:
		return {fault.mapped && take_guard && take_guard(fault.address) ? 0x80000001U : 0xc0000005U, {access, fault.address}, fault.instruction};
	case FaultKind::in_page:
		return {0xc0000006U, {access, fault.address, 0xc0000006U}, fault.instruction};
	case FaultKind::none:
	case FaultKind::protection:
		// The processor names no address for these, and neither does Windows.
		return {0xc0000005U, {0, wide ? ~uint64_t(0) : 0xffffffffU}, fault.instruction};
	case FaultKind::misaligned:
		return {0x80000002U, {}, fault.instruction};
	case FaultKind::privileged_instruction:
		return {0xc0000096U, {}, fault.instruction};
	case FaultKind::illegal_instruction:
		return {0xc000001dU, {}, fault.instruction};
	case FaultKind::divide_by_zero:
		return {0xc0000094U, {}, fault.instruction};
	case FaultKind::divide_overflow:
		return {0xc0000095U, {}, fault.instruction};
	case FaultKind::x87:
		return {float_status(fault.x87_status & ~fault.x87_control & 0x3f, fault.x87_status & 0x40), {0}, fault.instruction};
	case FaultKind::sse: {
		// MXCSR keeps its masks seven bits above the flags. A 32-bit program hears only of which kind the exceptions were: those found
		// before the operation ran, invalid, denormal and divide by zero, or those of its result.
		const uint32_t raised = fault.mxcsr & ~(fault.mxcsr >> 7) & 0x3f;
		const uint32_t status = wide ? float_status(raised, false) : raised & 0x07 ? 0xc00002b5U : 0xc00002b4U;
		return {status, {0, fault.mxcsr}, fault.instruction};
	}
	case FaultKind::breakpoint:
		return {0x80000003U, {0}, fault.instruction};
	case FaultKind::single_step:
		return {0x80000004U, {}, fault.instruction};
	case FaultKind::fast_fail:
		return {0xc0000409U, {fault.fast_fail_code}, fault.instruction};
	}
	return {0xc0000005U, {0, 0}, fault.instruction};
}

}

#pragma once

#include <cstdint>

namespace raven {

enum class FaultKind : uint8_t {
	none,
	// An access to memory that is not there or does not allow it.
	page,
	// An access the backing file cannot serve.
	in_page,
	// What the processor refuses without naming an address: one that is not canonical, a misaligned vector operand, a bad selector.
	protection,
	misaligned,
	privileged_instruction,
	illegal_instruction,
	divide_by_zero,
	// A quotient that does not fit its register.
	divide_overflow,
	x87,
	sse,
	breakpoint,
	single_step,
	// int 0x29, with the reason in ECX.
	fast_fail,
};

// The numbers are those an access violation carries.
enum class FaultAccess : uint8_t { read = 0, write = 1, execute = 8 };

// A fault of guest code in terms of the processor. The backend that runs the guest fills it; the exception Windows raises for it is
// worked out from this alone (see nt/processor_exception.h).
struct ProcessorFault {
	FaultKind kind = FaultKind::none;
	// The instruction that faulted, an int3 included.
	uint64_t instruction = 0;
	// For page and in_page: the address, how it was reached, and whether a page is mapped there and forbids the access.
	uint64_t address = 0;
	FaultAccess access = FaultAccess::read;
	bool mapped = false;
	// For x87 and sse: the flags raised and the masks beside them, as masked exceptions leave their flags set too.
	uint16_t x87_control = 0, x87_status = 0;
	uint32_t mxcsr = 0;
	uint32_t fast_fail_code = 0;
};

}

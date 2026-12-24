#pragma once

#include "cpu/processor_fault.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace raven {

// The exception Windows raises for a processor fault: its code, its parameters and the instruction both the record and the context
// name, so a handler that skips a breakpoint moves the context past it itself.
struct ProcessorException {
	uint32_t status = 0;
	std::vector<uint64_t> parameters;
	uint64_t address = 0;
};

// `wide` tells a 64-bit program from a 32-bit one. `take_guard` lifts the guard of the PAGE_GUARD page an address lies in and says
// whether there was one: touching such a page is a STATUS_GUARD_PAGE_VIOLATION. A fast fail is not dispatched: it ends the process.
ProcessorException processor_exception(const ProcessorFault &fault, bool wide, const std::function<bool(uint64_t)> &take_guard);

}

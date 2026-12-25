#pragma once

#include "api.h"

namespace raven {

// The parameters of a call in their order, for functions that take values of 64 bits, which are two words in a program of 32.
class ArgumentCursor {
public:
	explicit ArgumentCursor(ApiCall &call) : call(call), width(call.pointer_width()) {}
	uint64_t word() { return call[next++]; }
	uint32_t number() { return uint32_t(call[next++]); }
	uint64_t wide()
	{
		const uint64_t low = call[next++];
		return width == 8 ? low : uint32_t(low) | uint64_t(uint32_t(call[next++])) << 32;
	}

	ApiCall &call;
	const size_t width;

private:
	size_t next = 0;
};

}

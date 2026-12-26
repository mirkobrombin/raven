// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The library also held parts of the Concurrency Runtime. Those that newer versions still have come from concrt140.dll through the list of
// exported names; here are the ones they left behind, and data, which a library cannot pass on.

#include <Windows.h>

namespace Concurrency {
namespace details {

extern OLDER_EXPORT const unsigned char _Byte_reverse_table[256] = {
#include "../raven-concrt/reversed_bytes.inc"
};

namespace platform {

// Numbers for tasks as debuggers show them; 0 is none.
OLDER_EXPORT unsigned int __cdecl GetNextAsyncId()
{
	static volatile long last;
	return static_cast<unsigned int>(InterlockedIncrement(&last));
}

}

}
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#pragma once

#include "cpu/native_cpu.h"

#include <cstdint>
#include <span>

namespace raven {

// The CONTEXT of 32-bit code (716 bytes): its flags come first, the x87 state stands as FNSAVE writes it, and the extended registers are the FXSAVE
// area, whose x87 part says the same again.
namespace x86_context {
inline constexpr size_t size = 716;
inline constexpr uint32_t control = 1, integer = 2, segments = 4, floating = 8, debug = 0x10, extended = 0x20, machine = 0x10000, xstate_flags = 0x10040,
	everything = machine | control | integer | segments | floating | debug | extended;
}

// Fills the parts of a context that its flags ask for from a thread's state; the other bytes stay.
void read_x86_context(const NativeContext &native, std::span<uint8_t> context);
// Puts the parts that a context's flags name into a thread's registers and floating-point state. Segments and debug registers stay the host's.
void apply_x86_context(NativeContext &native, std::span<const uint8_t> context);

}

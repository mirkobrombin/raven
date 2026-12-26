#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace raven::translate {

// Code of the runtime that runs beside translated code, in the guest's own address space: x87.cpp and string_compare.cpp built
// freestanding for AArch64 (CMakeLists.txt), as one image for the runtime to copy into the code cache, in this process and in a VM alike. Built for general
// registers only, it leaves v0-v31, FPCR and FPSR alone, where the guest's XMM registers and MXCSR are. It reads and writes guest
// memory at guest addresses, so a bad operand faults as a load or store of translated code does.
std::span<const uint8_t> guest_core();

// The entries, as offsets into the image.
// Keeps what AAPCS64 keeps. x0 = CpuState, x1 = X87Operation, x2 = the memory operand's address; returns an X87Result.
constexpr size_t guest_core_x87 = 0;
// Keeps x9-x15 too. x0 = CpuState, with the XMM operands in it, x1 = StringCompare, x2 = the memory operand's address.
constexpr size_t guest_core_string_compare = 4;
// guest_core_x87 for translated code itself, without a gate: keeps the return address in CpuState::core_return first.
constexpr size_t guest_core_x87_direct = 8;

}

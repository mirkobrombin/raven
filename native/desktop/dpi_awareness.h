/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace raven {

// How a program, a thread or a window takes to scaling, in the numbers Windows shows for its contexts: the awareness in the low bits, the
// resolution a system aware one was made for above them, and a mark for a context that stands for the process's own.
namespace dpi_context {
inline constexpr uint32_t unaware = 0x6010, system_aware = 0x6011, per_monitor = 0x12, per_monitor_second = 0x22, unaware_drawn_scaled = 0x40006010;
inline constexpr uint32_t of_process = 0x80000000;
inline constexpr uint32_t at_resolution(uint32_t dpi) { return dpi << 8 | 0x11; }

// The context a program names by a number or by one of the constants of the headers, of which one is for the resolution of the system;
// nothing for what is not one.
std::optional<uint32_t> named(uint64_t given, uint32_t system_dpi);
// 0 unaware, 1 aware of the system's resolution, 2 aware of each monitor's.
uint32_t awareness(uint32_t context);
// The resolution a context draws at, zero when it is the monitor's.
uint32_t resolution(uint32_t context);
// Whether the context is for the resolution the system has.
bool usable(uint32_t context, uint32_t system_dpi);
// What the manifest of a program asks for.
std::optional<uint32_t> of_manifest(std::string_view manifest);
}

}

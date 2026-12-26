// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#pragma once

#include <cstdint>

namespace raven {

// The other case of a UTF-16 unit and its classes as Windows has them, which are not those of the host's C library.
char16_t windows_upper(char16_t unit, bool linguistic = false);
char16_t windows_lower(char16_t unit, bool linguistic = false);
// The classes of a kind: 1, 2 or 4 for CT_CTYPE1, CT_CTYPE2 and CT_CTYPE3.
uint16_t windows_class(uint32_t kind, char16_t unit);
// What a code page writes for a character that it lacks but has something alike for, a lead byte in the upper half; -1 if it has nothing.
int windows_best_fit(uint32_t code_page, char16_t unit);

}

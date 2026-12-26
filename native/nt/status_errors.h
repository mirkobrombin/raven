// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#pragma once

#include <cstdint>

namespace raven {

// The Win32 error a status of the kernel stands for, ERROR_MR_MID_NOT_FOUND (317) when it stands for none.
uint32_t error_of_status(uint32_t status);

}

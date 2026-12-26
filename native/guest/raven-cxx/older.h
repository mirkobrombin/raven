// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// What every file of Microsoft's C++ library sees first when it is built as the library of an older Visual C++. The library then stands on that
// compiler's C runtime, whose conversion state is a plain int, and scripts/provision-cxx.py has put raven_state where the source names mbstate_t.

#pragma once

#ifndef RC_INVOKED
#ifdef __cplusplus
using raven_state = int;
#endif
#endif

#define OLDER_EXPORT __declspec(dllexport)

// A member of a class that the library of 2008 exports whole, which a program takes on its own.
#ifdef _CRTBLD
#define OLDER_MEMBER
#else
#define OLDER_MEMBER _CRTIMP2_PURE_IMPORT
#endif

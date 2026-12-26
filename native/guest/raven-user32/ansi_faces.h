/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_ANSI_FACES_H
#define RAVEN_ANSI_FACES_H

#include <windows.h>
#include "ansi_windows.h"

enum { FACE_TAKES_WIDE, FACE_TAKES_NARROW };

/* What a face does with a message: hands it to the procedure behind it in the characters that one takes. */
LRESULT face_convert(BOOL to_narrow, WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy);

LRESULT call_window_procedure(WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy);

/* A narrow procedure as the desktop keeps it, and a procedure the desktop keeps as a narrow function shows it. */
WNDPROC face_taking_wide(WNDPROC narrow);
WNDPROC face_taking_narrow(WNDPROC wide);

/* Whether the desktop keeps the procedure for a narrow one, and whether that is one of the system's own. */
BOOL face_hides_narrow(WNDPROC procedure, BOOL *system);

/* What a caller with characters of a kind can call straight away instead of a face. */
WNDPROC face_behind(WNDPROC procedure, BOOL narrow);

/* One of the system's own wide procedures in the guise of its narrow one, or nothing when it has none. */
WNDPROC face_marked(WNDPROC wide);

#endif

/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_ANSI_WINDOWS_H
#define RAVEN_ANSI_WINDOWS_H

#include <windows.h>

/* Hands a message in wide characters to a dialog procedure that takes narrow ones. */
INT_PTR ansi_call_dialog(HWND dialog, DLGPROC procedure, UINT message, WPARAM wide, LPARAM lengthy);

/* The system's own classes have a procedure of each kind: names the narrow one of a wide one. */
void ansi_own_procedure(WNDPROC wide);

/* Has a window of one of the system's classes count as made by a narrow function. */
void ansi_mark(HWND window);

/* Whether the window is a dialog, and then whether its procedure takes narrow characters. */
BOOL dialog_kind(HWND window, BOOL *narrow);

#endif

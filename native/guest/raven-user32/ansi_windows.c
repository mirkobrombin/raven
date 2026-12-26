/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The functions of windows and messages that take narrow characters. */
#include "ansi_faces.h"
#include "ansi_messages.h"

#undef GetWindowLongPtrA
#undef SetWindowLongPtrA
#undef GetClassLongPtrA
#undef SetClassLongPtrA

/* ---- between a procedure and its messages ---- */

static LRESULT pass_to_procedure(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return call_window_procedure((WNDPROC)way->procedure, window, message, wide, lengthy);
}

static LRESULT pass_to_dialog(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return (INT_PTR)call_window_procedure((WNDPROC)way->procedure, window, message, wide, lengthy);
}

LRESULT face_convert(BOOL to_narrow, WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	const struct ansi_way way = {pass_to_procedure, (void *)procedure};
	return to_narrow ? ansi_to_narrow(&way, window, message, wide, lengthy) : ansi_to_wide(&way, window, message, wide, lengthy);
}

INT_PTR ansi_call_dialog(HWND dialog, DLGPROC procedure, UINT message, WPARAM wide, LPARAM lengthy)
{
	const struct ansi_way way = {pass_to_dialog, (void *)face_behind((WNDPROC)procedure, TRUE), TRUE};
	return ansi_to_narrow(&way, dialog, message, wide, lengthy);
}

LRESULT WINAPI CallWindowProcA(WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (!procedure) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	return call_window_procedure(face_behind(procedure, TRUE), window, message, wide, lengthy);
}

LRESULT WINAPI CallWindowProcW(WNDPROC procedure, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	if (!procedure) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	return call_window_procedure(face_behind(procedure, FALSE), window, message, wide, lengthy);
}

static LRESULT pass_to_default(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return DefWindowProcW(window, message, wide, lengthy);
}

LRESULT WINAPI DefWindowProcA(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	static const struct ansi_way way = {pass_to_default};
	return ansi_to_wide(&way, window, message, wide, lengthy);
}

static LRESULT pass_to_document(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return DefMDIChildProcW(window, message, wide, lengthy);
}

LRESULT WINAPI DefMDIChildProcA(HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	static const struct ansi_way way = {pass_to_document};
	return ansi_to_wide(&way, window, message, wide, lengthy);
}

static LRESULT pass_to_frame(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	return DefFrameProcW(window, (HWND)way->options, message, wide, lengthy);
}

LRESULT WINAPI DefFrameProcA(HWND frame, HWND client, UINT message, WPARAM wide, LPARAM lengthy)
{
	const struct ansi_way way = {pass_to_frame, NULL, FALSE, FALSE, client};
	return ansi_to_wide(&way, frame, message, wide, lengthy);
}

/* ---- sending ---- */

/* A window whose own procedure is a narrow one of the program's. */
static BOOL narrow_window(HWND window)
{
	BOOL system;
	return face_hides_narrow((WNDPROC)GetWindowLongPtrW(window, GWLP_WNDPROC), &system) && !system;
}

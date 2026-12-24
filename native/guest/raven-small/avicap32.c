/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* avicap32.dll: capture windows of Video for Windows on a machine without a capture driver. The window is there and keeps what a program
 * gives it, and no driver connects to it. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <vfw.h>

#define EXPORT __declspec(dllexport)

static HINSTANCE self;
static const WCHAR window_class[] = L"AVICAP32";

static LRESULT CALLBACK window_message(HWND window, UINT message, WPARAM first, LPARAM second)
{
	if (message == WM_CAP_SET_USER_DATA) {
		SetWindowLongPtrW(window, GWLP_USERDATA, second);
		return TRUE;
	}
	if (message == WM_CAP_GET_USER_DATA)
		return GetWindowLongPtrW(window, GWLP_USERDATA);
	/* Every other question to the window is about its driver. */
	if (message >= WM_CAP_START && message <= WM_CAP_END)
		return FALSE;
	return DefWindowProcW(window, message, first, second);
}

EXPORT HWND WINAPI capCreateCaptureWindowW(LPCWSTR name, DWORD style, int x, int y, int width, int height, HWND parent, int id)
{
	WNDCLASSW kind = {CS_DBLCLKS | CS_VREDRAW | CS_HREDRAW, window_message, 0, 0, self, NULL, NULL, (HBRUSH)(COLOR_APPWORKSPACE + 1), NULL, window_class};
	kind.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	if (!RegisterClassW(&kind) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
		return NULL;
	return CreateWindowExW(0, window_class, name, style, x, y, width, height, parent, (HMENU)(INT_PTR)id, self, NULL);
}

EXPORT HWND WINAPI capCreateCaptureWindowA(LPCSTR name, DWORD style, int x, int y, int width, int height, HWND parent, int id)
{
	WCHAR wide[256];
	if (name && !MultiByteToWideChar(CP_ACP, 0, name, -1, wide, ARRAYSIZE(wide)))
		wide[ARRAYSIZE(wide) - 1] = 0;
	return capCreateCaptureWindowW(name ? wide : NULL, style, x, y, width, height, parent, id);
}

EXPORT BOOL WINAPI capGetDriverDescriptionW(UINT index, LPWSTR name, int name_size, LPWSTR version, int version_size)
{
	if (name && name_size > 0)
		*name = 0;
	if (version && version_size > 0)
		*version = 0;
	return FALSE;
}

EXPORT BOOL WINAPI capGetDriverDescriptionA(UINT index, LPSTR name, int name_size, LPSTR version, int version_size)
{
	if (name && name_size > 0)
		*name = 0;
	if (version && version_size > 0)
		*version = 0;
	return FALSE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	self = instance;
	return TRUE;
}

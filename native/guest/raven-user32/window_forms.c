/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0a00
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include "user32_private.h"

/* The calls of user32 that stand on others of it: older and narrow forms, points in physical pixels, icons, the keyboard's scan codes and
 * what no window here has. */

VOID WINAPI SetLastErrorEx(DWORD error, DWORD kind) { SetLastError(error); }
BOOL WINAPI SetMessageQueue(int size) { return TRUE; }
BOOL WINAPI SoundSentry(VOID) { return TRUE; }
VOID WINAPI SetDebugErrorLevel(DWORD level) {}
DWORD WINAPI GetAppCompatFlags(HTASK task) { return 0; }
DWORD WINAPI GetAppCompatFlags2(HTASK task) { return 0; }
BOOL WINAPI RegisterTasklist(HWND window) { return TRUE; }
BOOL WINAPI RegisterLogonProcess(HANDLE process, BOOL logon) { return FALSE; }
BOOL WINAPI SwitchDesktopWithFade(HDESK desktop, DWORD duration) { return SwitchDesktop(desktop); }
BOOL WINAPI UserHandleGrantAccess(HANDLE object, HANDLE job, BOOL grant) { return TRUE; }
HDESK WINAPI CreateDesktopExW(LPCWSTR name, LPCWSTR device, DEVMODEW *mode, DWORD flags, ACCESS_MASK access, SECURITY_ATTRIBUTES *security, ULONG heap,
	void *unused)
{
	return CreateDesktopW(name, device, mode, flags, access, security);
}

HDESK WINAPI CreateDesktopExA(LPCSTR name, LPCSTR device, DEVMODEA *mode, DWORD flags, ACCESS_MASK access, SECURITY_ATTRIBUTES *security, ULONG heap,
	void *unused)
{
	return CreateDesktopA(name, device, mode, flags, access, security);
}

/* The hooks SetWindowsHook made, which their procedure and not a handle takes away. */
static struct {
	int kind;
	HOOKPROC procedure;
	HHOOK hook;
} old_hooks[16];

static HHOOK set_old_hook(int kind, HOOKPROC procedure, BOOL wide)
{
	const HHOOK hook = wide ? SetWindowsHookExW(kind, procedure, NULL, GetCurrentThreadId()) : SetWindowsHookExA(kind, procedure, NULL, GetCurrentThreadId());
	for (int index = 0; hook && index < (int)ARRAYSIZE(old_hooks); ++index)
		if (!old_hooks[index].hook) {
			old_hooks[index].kind = kind;
			old_hooks[index].procedure = procedure;
			old_hooks[index].hook = hook;
			break;
		}
	return hook;
}

HHOOK WINAPI SetWindowsHookA(int kind, HOOKPROC procedure) { return set_old_hook(kind, procedure, FALSE); }
HHOOK WINAPI SetWindowsHookW(int kind, HOOKPROC procedure) { return set_old_hook(kind, procedure, TRUE); }

BOOL WINAPI UnhookWindowsHook(int kind, HOOKPROC procedure)
{
	for (int index = 0; index < (int)ARRAYSIZE(old_hooks); ++index)
		if (old_hooks[index].hook && old_hooks[index].kind == kind && old_hooks[index].procedure == procedure) {
			const HHOOK hook = old_hooks[index].hook;
			old_hooks[index].hook = NULL;
			return UnhookWindowsHookEx(hook);
		}
	SetLastError(ERROR_INVALID_HOOK_HANDLE);
	return FALSE;
}

/* A message sent here has its answer at once, and the routine learns it before the call returns. */
BOOL WINAPI SendMessageCallbackA(HWND window, UINT message, WPARAM wparam, LPARAM lparam, SENDASYNCPROC routine, ULONG_PTR data)
{
	if (window != HWND_BROADCAST && !IsWindow(window)) {
		SetLastError(ERROR_INVALID_WINDOW_HANDLE);
		return FALSE;
	}
	const LRESULT answer = SendMessageA(window, message, wparam, lparam);
	if (routine)
		routine(window, message, data, answer);
	return TRUE;
}

/* The names without a letter are those of the narrow forms. */
#undef CallMsgFilter
#undef IsDialogMessage
#undef TranslateAccelerator
#undef RealGetWindowClass
#undef GetWindowModuleFileName
#undef GetAltTabInfo
BOOL WINAPI CallMsgFilter(MSG *message, int code) { return CallMsgFilterA(message, code); }
BOOL WINAPI IsDialogMessage(HWND dialog, MSG *message) { return IsDialogMessageA(dialog, message); }
int WINAPI TranslateAccelerator(HWND window, HACCEL table, MSG *message) { return TranslateAcceleratorA(window, table, message); }
UINT WINAPI RealGetWindowClass(HWND window, LPSTR text, UINT size) { return RealGetWindowClassA(window, text, size); }

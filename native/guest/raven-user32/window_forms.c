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

/* The module of a window of this program; another program's is not told, as Windows does not. */
UINT WINAPI GetWindowModuleFileNameW(HWND window, LPWSTR text, UINT size)
{
	DWORD process = 0;
	GetWindowThreadProcessId(window, &process);
	if (process != GetCurrentProcessId())
		return 0;
	return GetModuleFileNameW((HMODULE)GetWindowLongPtrW(window, GWLP_HINSTANCE), text, size);
}

UINT WINAPI GetWindowModuleFileNameA(HWND window, LPSTR text, UINT size)
{
	DWORD process = 0;
	GetWindowThreadProcessId(window, &process);
	if (process != GetCurrentProcessId())
		return 0;
	return GetModuleFileNameA((HMODULE)GetWindowLongPtrW(window, GWLP_HINSTANCE), text, size);
}

UINT WINAPI GetWindowModuleFileName(HWND window, LPSTR text, UINT size) { return GetWindowModuleFileNameA(window, text, size); }

/* There is no window that switches between tasks to ask about. */
BOOL WINAPI GetAltTabInfoW(HWND window, int item, ALTTABINFO *about, LPWSTR text, UINT size)
{
	SetLastError(ERROR_INVALID_WINDOW_HANDLE);
	return FALSE;
}

BOOL WINAPI GetAltTabInfoA(HWND window, int item, ALTTABINFO *about, LPSTR text, UINT size)
{
	SetLastError(ERROR_INVALID_WINDOW_HANDLE);
	return FALSE;
}

BOOL WINAPI GetAltTabInfo(HWND window, int item, ALTTABINFO *about, LPSTR text, UINT size) { return GetAltTabInfoA(window, item, about, text, size); }

/* Asks a window to close and, when it does not, ends its program if the caller insists. */
BOOL WINAPI EndTask(HWND window, BOOL shut_down, BOOL force)
{
	DWORD_PTR answer;
	DWORD id = 0;
	if (!GetWindowThreadProcessId(window, &id)) {
		SetLastError(ERROR_INVALID_WINDOW_HANDLE);
		return FALSE;
	}
	if (SendMessageTimeoutW(window, WM_CLOSE, 0, 0, SMTO_ABORTIFHUNG, 5000, &answer) && !IsWindow(window))
		return TRUE;
	if (!force)
		return FALSE;
	const HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, id);
	const BOOL ended = process && TerminateProcess(process, 0);
	if (process)
		CloseHandle(process);
	return ended;
}

static HWND progman, taskman;
HWND WINAPI GetProgmanWindow(VOID) { return progman; }
HWND WINAPI GetTaskmanWindow(VOID) { return taskman; }
HWND WINAPI SetProgmanWindow(HWND window) { return progman = window; }
HWND WINAPI SetTaskmanWindow(HWND window) { return taskman = window; }

BOOL WINAPI IsTopLevelWindow(HWND window) { return IsWindow(window) && GetAncestor(window, GA_PARENT) == GetDesktopWindow(); }
int WINAPI GetWindowRgnEx(HWND window, HRGN region, UINT unused) { return GetWindowRgn(window, region); }

/* The session and the input of the machine belong to the person at the host, not to a program. */
BOOL WINAPI LockWorkStation(VOID)
{
	SetLastError(ERROR_ACCESS_DENIED);
	return FALSE;
}

BOOL WINAPI BlockInput(BOOL block)
{
	SetLastError(ERROR_ACCESS_DENIED);
	return FALSE;
}

BOOL WINAPI LockSetForegroundWindow(UINT code)
{
	if (code == LSFW_LOCK || code == LSFW_UNLOCK)
		return TRUE;
	SetLastError(ERROR_INVALID_PARAMETER);
	return FALSE;
}

/* Physical points are those of the screen, which every window here measures in. */
BOOL WINAPI GetPhysicalCursorPos(POINT *point) { return GetCursorPos(point); }
BOOL WINAPI SetPhysicalCursorPos(int x, int y) { return SetCursorPos(x, y); }
HWND WINAPI WindowFromPhysicalPoint(POINT point) { return WindowFromPoint(point); }
BOOL WINAPI LogicalToPhysicalPoint(HWND window, POINT *point) { return point && IsWindow(window); }
BOOL WINAPI PhysicalToLogicalPoint(HWND window, POINT *point) { return point && IsWindow(window); }
BOOL WINAPI LogicalToPhysicalPointForPerMonitorDPI(HWND window, POINT *point) { return point && (!window || IsWindow(window)); }
BOOL WINAPI PhysicalToLogicalPointForPerMonitorDPI(HWND window, POINT *point) { return point && (!window || IsWindow(window)); }

/* The history of the mouse is where it is now: that one point when the caller names it, and none otherwise. */
int WINAPI GetMouseMovePointsEx(UINT size, MOUSEMOVEPOINT *from, MOUSEMOVEPOINT *points, int count, DWORD resolution)
{
	POINT now;
	if (size != sizeof *from || !from || (count && !points) || count < 0 || count > 64 ||
		(resolution != GMMP_USE_DISPLAY_POINTS && resolution != GMMP_USE_HIGH_RESOLUTION_POINTS)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return -1;
	}
	if (!GetCursorPos(&now) || LOWORD(from->x) != LOWORD(now.x) || LOWORD(from->y) != LOWORD(now.y)) {
		SetLastError(ERROR_POINT_NOT_FOUND);
		return -1;
	}
	if (!count)
		return 0;
	points->x = LOWORD(now.x);
	points->y = LOWORD(now.y);
	points->time = from->time ? from->time : GetTickCount();
	points->dwExtraInfo = 0;
	return 1;
}

/* The pointer of the desktop is the host's theme's. The cursor given goes, as the call says it does. */
BOOL WINAPI SetSystemCursor(HCURSOR cursor, DWORD id)
{
	ICONINFO about;
	if (!GetIconInfo(cursor, &about)) {
		SetLastError(ERROR_INVALID_CURSOR_HANDLE);
		return FALSE;
	}
	DeleteObject(about.hbmMask);
	if (about.hbmColor)
		DeleteObject(about.hbmColor);
	DestroyCursor(cursor);
	return TRUE;
}

/* What is told beyond GetIconInfo is the module and resource an icon came from, which it does not keep. */
BOOL WINAPI GetIconInfoExW(HICON icon, ICONINFOEXW *asked)
{
	ICONINFO about;
	if (!asked || asked->cbSize != sizeof *asked) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	if (!GetIconInfo(icon, &about))
		return FALSE;
	asked->fIcon = about.fIcon;
	asked->xHotspot = about.xHotspot;
	asked->yHotspot = about.yHotspot;
	asked->hbmMask = about.hbmMask;
	asked->hbmColor = about.hbmColor;
	asked->wResID = 0;
	asked->szModName[0] = asked->szResName[0] = 0;
	return TRUE;
}

BOOL WINAPI GetIconInfoExA(HICON icon, ICONINFOEXA *asked)
{
	ICONINFOEXW about = {sizeof about};
	if (!asked || asked->cbSize != sizeof *asked) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	if (!GetIconInfoExW(icon, &about))
		return FALSE;
	asked->fIcon = about.fIcon;
	asked->xHotspot = about.xHotspot;
	asked->yHotspot = about.yHotspot;
	asked->hbmMask = about.hbmMask;
	asked->hbmColor = about.hbmColor;
	asked->wResID = 0;
	asked->szModName[0] = asked->szResName[0] = 0;
	return TRUE;
}

int WINAPI LookupIconIdFromDirectory(PBYTE directory, BOOL icon)
{
	return LookupIconIdFromDirectoryEx(directory, icon, GetSystemMetrics(icon ? SM_CXICON : SM_CXCURSOR), GetSystemMetrics(icon ? SM_CYICON : SM_CYCURSOR),
		LR_DEFAULTCOLOR);
}

UINT WINAPI PrivateExtractIconsA(LPCSTR file, int index, int width, int height, HICON *icons, UINT *ids, UINT count, UINT flags)
{
	WCHAR wide[MAX_PATH];
	return MultiByteToWideChar(CP_ACP, 0, file, -1, wide, MAX_PATH) ? PrivateExtractIconsW(wide, index, width, height, icons, ids, count, flags) : 0;
}

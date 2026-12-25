/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* ctl3d32.dll: gave the controls of Windows 3.1 their depth. Windows draws them so by itself since then, and the library only agrees. */
#include <windows.h>

#define EXPORT __declspec(dllexport)

EXPORT WORD WINAPI Ctl3dGetVer(void) { return MAKEWORD(31, 2); }
EXPORT BOOL WINAPI Ctl3dRegister(HINSTANCE program) { return TRUE; }
EXPORT BOOL WINAPI Ctl3dUnregister(HINSTANCE program) { return TRUE; }
EXPORT BOOL WINAPI Ctl3dEnabled(void) { return TRUE; }
EXPORT BOOL WINAPI Ctl3dAutoSubclass(HINSTANCE program) { return TRUE; }
EXPORT BOOL WINAPI Ctl3dAutoSubclassEx(HINSTANCE program, DWORD flags) { return TRUE; }
EXPORT BOOL WINAPI Ctl3dUnAutoSubclass(void) { return TRUE; }
EXPORT BOOL WINAPI Ctl3dIsAutoSubclass(void) { return TRUE; }
EXPORT BOOL WINAPI Ctl3dColorChange(void) { return TRUE; }
EXPORT void WINAPI Ctl3dWinIniChange(void) {}
EXPORT BOOL WINAPI Ctl3dSubclassCtl(HWND control) { return IsWindow(control); }
EXPORT BOOL WINAPI Ctl3dSubclassCtlEx(HWND control, int kind) { return IsWindow(control); }
EXPORT BOOL WINAPI Ctl3dUnsubclassCtl(HWND control) { return IsWindow(control); }
EXPORT BOOL WINAPI Ctl3dSubclassDlg(HWND dialog, WORD flags) { return IsWindow(dialog); }
EXPORT BOOL WINAPI Ctl3dSubclassDlgEx(HWND dialog, DWORD flags) { return IsWindow(dialog); }
EXPORT BOOL WINAPI Ctl3dSetStyle(HINSTANCE program, char *name, WORD style) { return TRUE; }
/* No brush of its own: the dialog uses the system's. */
EXPORT HBRUSH WINAPI Ctl3dCtlColor(HDC dc, LPARAM control) { return NULL; }
EXPORT HBRUSH WINAPI Ctl3dCtlColorEx(UINT message, WPARAM dc, LPARAM control) { return NULL; }
EXPORT LRESULT WINAPI Ctl3dDlgFramePaint(HWND window, UINT message, WPARAM first, LPARAM second) { return DefWindowProcA(window, message, first, second); }
EXPORT LRESULT WINAPI Ctl3dDlgProc(HWND window, UINT message, WPARAM first, LPARAM second) { return DefDlgProcA(window, message, first, second); }

static LRESULT pass_on(const char *class_name, HWND window, UINT message, WPARAM first, LPARAM second)
{
	WNDCLASSA class;
	return GetClassInfoA(NULL, class_name, &class) ? CallWindowProcA(class.lpfnWndProc, window, message, first, second) : DefWindowProcA(window, message, first, second);
}

#define CONTROL(name, class_name) \
	EXPORT LRESULT WINAPI name(HWND window, UINT message, WPARAM first, LPARAM second) { return pass_on(class_name, window, message, first, second); }

CONTROL(BtnWndProc3d, "Button")
CONTROL(EditWndProc3d, "Edit")
CONTROL(ListWndProc3d, "ListBox")
CONTROL(ComboWndProc3d, "ComboBox")
CONTROL(StaticWndProc3d, "Static")

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}

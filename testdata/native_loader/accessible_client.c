/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The accessible objects of windows: a dialog's controls described by themselves, and a window that answers with an object of its own.
 * The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <oleauto.h>
#include <oleacc.h>

static IAccessible *offered;

static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_GETOBJECT && offered && (LONG)lparam == OBJID_CLIENT)
		return LresultFromObject(&IID_IAccessible, wparam, (IUnknown *)offered);
	return DefWindowProcW(window, message, wparam, lparam);
}

static VARIANT number(LONG value)
{
	VARIANT result;
	V_VT(&result) = VT_I4;
	V_I4(&result) = value;
	return result;
}

static BOOL is_text(BSTR text, const WCHAR *expected)
{
	const BOOL same = text && !lstrcmpW(text, expected);
	SysFreeString(text);
	return same;
}

static IAccessible *client_of(HWND window)
{
	IAccessible *object = NULL;
	AccessibleObjectFromWindow(window, (DWORD)OBJID_CLIENT, &IID_IAccessible, (void **)&object);
	return object;
}

static int check_words(void)
{
	WCHAR text[32];
	char narrow[32];
	if (GetRoleTextW(ROLE_SYSTEM_PUSHBUTTON, NULL, 0) != 11 || GetRoleTextW(ROLE_SYSTEM_PUSHBUTTON, text, 32) != 11 || lstrcmpW(text, L"push button"))
		return 10;
	if (GetStateTextA(STATE_SYSTEM_FOCUSED, narrow, 32) != 7 || lstrcmpA(narrow, "focused") || GetStateTextA(0, narrow, 4) != 3 || lstrcmpA(narrow, "nor"))
		return 11;
	return GetRoleTextW(500, text, 32) || text[0] ? 12 : 0;
}

static int check_controls(HWND button, HWND edit, HWND list)
{
	IAccessible *object = client_of(button);
	VARIANT role, state;
	BSTR text = NULL;
	LONG count = 0, x, y, width, height;
	HWND window = NULL;
	RECT area;
	if (!object || IAccessible_get_accRole(object, number(0), &role) != S_OK || V_I4(&role) != ROLE_SYSTEM_CHECKBUTTON)
		return 20;
	if (IAccessible_get_accName(object, number(0), &text) != S_OK || !is_text(text, L"Remember me"))
		return 21;
	if (IAccessible_get_accKeyboardShortcut(object, number(0), &text) != S_OK || !is_text(text, L"Alt+r"))
		return 22;
	SendMessageW(button, BM_SETCHECK, BST_CHECKED, 0);
	if (IAccessible_get_accState(object, number(0), &state) != S_OK || !(V_I4(&state) & STATE_SYSTEM_CHECKED))
		return 23;
	GetClientRect(button, &area);
	if (IAccessible_accLocation(object, &x, &y, &width, &height, number(0)) != S_OK || width != area.right || height != area.bottom)
		return 24;
	if (WindowFromAccessibleObject(object, &window) != S_OK || window != button || IAccessible_Release(object))
		return 25;
	object = client_of(edit);
	if (!object || IAccessible_get_accName(object, number(0), &text) != S_OK || !is_text(text, L"Name:") || IAccessible_get_accValue(object, number(0), &text) != S_OK || !is_text(text, L"typed"))
		return 26;
	IAccessible_Release(object);
	object = client_of(list);
	if (!object || IAccessible_get_accChildCount(object, &count) != S_OK || count != 2 || IAccessible_get_accName(object, number(2), &text) != S_OK || !is_text(text, L"second"))
		return 27;
	if (IAccessible_get_accName(object, number(3), &text) != E_INVALIDARG || IAccessible_accSelect(object, SELFLAG_TAKESELECTION, number(2)) != S_OK || SendMessageW(list, LB_GETCURSEL, 0, 0) != 1)
		return 28;
	IAccessible_Release(object);
	return 0;
}

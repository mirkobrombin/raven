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

static int check_window(HWND window, HWND button)
{
	IAccessible *client = client_of(window), *frame = NULL, *first = NULL;
	VARIANT children[8], role;
	IDispatch *parent = NULL;
	LONG obtained = 0;
	HWND found = NULL;
	TITLEBARINFO title = {sizeof title};
	if (!client || AccessibleChildren(client, 0, 8, children, &obtained) != S_FALSE || obtained != 4 || V_VT(&children[0]) != VT_DISPATCH)
		return 30;
	if (IDispatch_QueryInterface(V_DISPATCH(&children[0]), &IID_IAccessible, (void **)&first) != S_OK || WindowFromAccessibleObject(first, &found) != S_OK || found != button)
		return 31;
	IAccessible_Release(first);
	while (obtained--)
		VariantClear(&children[obtained]);
	if (IAccessible_get_accParent(client, &parent) != S_OK || IDispatch_QueryInterface(parent, &IID_IAccessible, (void **)&frame) != S_OK ||
		IAccessible_get_accRole(frame, number(0), &role) != S_OK || V_I4(&role) != ROLE_SYSTEM_WINDOW)
		return 32;
	IDispatch_Release(parent);
	IAccessible_Release(frame);
	if (!GetTitleBarInfo(window, &title) || title.rcTitleBar.right <= title.rcTitleBar.left || title.rgstate[5] || !(title.rgstate[4] & STATE_SYSTEM_INVISIBLE))
		return 33;
	/* The window answers with an object of its own, here the one of its button. */
	offered = client_of(button);
	first = client_of(window);
	if (!first || IAccessible_get_accRole(first, number(0), &role) != S_OK || V_I4(&role) != ROLE_SYSTEM_CHECKBUTTON)
		return 34;
	IAccessible_Release(first);
	IAccessible_Release(offered);
	offered = NULL;
	return IAccessible_Release(client) ? 35 : 0;
}

int raven_entry(void)
{
	static WNDCLASSW description;
	HWND window, button, edit, list;
	int failed = check_words();
	if (failed)
		return failed;
	description.lpfnWndProc = procedure;
	description.lpszClassName = L"AccessibleClient";
	RegisterClassW(&description);
	window = CreateWindowExW(0, description.lpszClassName, L"Accessible", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 400, 300, NULL, NULL, NULL, NULL);
	button = CreateWindowExW(0, L"Button", L"&Remember me", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 10, 10, 120, 20, window, NULL, NULL, NULL);
	CreateWindowExW(0, L"Static", L"&Name:", WS_CHILD | WS_VISIBLE, 10, 40, 60, 20, window, NULL, NULL, NULL);
	edit = CreateWindowExW(0, L"Edit", L"typed", WS_CHILD | WS_VISIBLE, 80, 40, 100, 20, window, NULL, NULL, NULL);
	list = CreateWindowExW(0, L"ListBox", NULL, WS_CHILD | WS_VISIBLE, 10, 80, 100, 80, window, NULL, NULL, NULL);
	if (!window || !button || !edit || !list)
		return 1;
	SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"first");
	SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"second");
	if (!(failed = check_controls(button, edit, list)))
		failed = check_window(window, button);
	DestroyWindow(window);
	return failed;
}

/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven accessibility component: the flat functions of oleacc.dll. A program answers WM_GETOBJECT with a number that stands for its object;
 * the number is good for one use, in the process that made it. */
#define INITGUID
#include "oleacc.h"

/* The IAccessibleHandler of a proxy, the marshaled object of another process, is not made: its windows get the standard object. */
#define LENT_OBJECTS 64

static CRITICAL_SECTION guard;
static struct {
	IUnknown *object;
	DWORD number;
} lent[LENT_OBJECTS];
static DWORD last_number;

LRESULT WINAPI LresultFromObject(REFIID riid, WPARAM wparam, LPUNKNOWN object)
{
	IUnknown *wanted = NULL, *old;
	HRESULT result;
	DWORD number;
	if (!object)
		return E_INVALIDARG;
	result = IUnknown_QueryInterface(object, riid, (void **)&wanted);
	if (FAILED(result))
		return result;
	EnterCriticalSection(&guard);
	/* A number nobody took goes when its place is needed again. Numbers are positive, as an answer to the message has to be. */
	last_number = last_number % 0x7ffffff0 + 1;
	number = last_number;
	old = lent[number % LENT_OBJECTS].object;
	lent[number % LENT_OBJECTS].object = wanted;
	lent[number % LENT_OBJECTS].number = number;
	LeaveCriticalSection(&guard);
	if (old)
		IUnknown_Release(old);
	return (LRESULT)number;
}

HRESULT WINAPI ObjectFromLresult(LRESULT answer, REFIID riid, WPARAM wparam, void **out)
{
	IUnknown *object = NULL;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (answer <= 0 || answer > 0x7fffffff)
		return E_FAIL;
	EnterCriticalSection(&guard);
	if (lent[answer % LENT_OBJECTS].number == (DWORD)answer) {
		object = lent[answer % LENT_OBJECTS].object;
		lent[answer % LENT_OBJECTS].object = NULL;
		lent[answer % LENT_OBJECTS].number = 0;
	}
	LeaveCriticalSection(&guard);
	if (!object)
		return E_FAIL;
	result = IUnknown_QueryInterface(object, riid, out);
	IUnknown_Release(object);
	return result;
}

HRESULT window_object(HWND window, DWORD identifier, REFIID riid, void **out)
{
	DWORD_PTR answer = 0;
	DWORD process = 0;
	GetWindowThreadProcessId(window, &process);
	/* Another process's number means nothing here. */
	if (process == GetCurrentProcessId() && SendMessageTimeoutW(window, WM_GETOBJECT, 0, (LPARAM)(LONG)identifier, SMTO_ABORTIFHUNG, 5000, &answer) && (LRESULT)answer > 0 &&
		SUCCEEDED(ObjectFromLresult((LRESULT)answer, riid, 0, out)))
		return S_OK;
	return create_window_object(window, (LONG)identifier, riid, out);
}

HRESULT WINAPI AccessibleObjectFromWindow(HWND window, DWORD identifier, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return IsWindow(window) ? window_object(window, identifier, riid, out) : E_FAIL;
}

HRESULT WINAPI CreateStdAccessibleObject(HWND window, LONG identifier, REFIID riid, void **out)
{
	return create_window_object(window, identifier, riid, out);
}

HRESULT WINAPI CreateStdAccessibleProxyW(HWND window, LPCWSTR name, LONG identifier, REFIID riid, void **out)
{
	return create_window_object(window, identifier, riid, out);
}

HRESULT WINAPI CreateStdAccessibleProxyA(HWND window, LPCSTR name, LONG identifier, REFIID riid, void **out)
{
	return create_window_object(window, identifier, riid, out);
}

HRESULT WINAPI WindowFromAccessibleObject(IAccessible *object, HWND *window)
{
	IOleWindow *place;
	HRESULT result;
	if (!object || !window)
		return E_INVALIDARG;
	*window = NULL;
	IAccessible_AddRef(object);
	/* An object without a window of its own is in that of one of its parents. */
	for (;;) {
		IDispatch *above = NULL;
		IAccessible *parent = NULL;
		if (SUCCEEDED(IAccessible_QueryInterface(object, &IID_IOleWindow, (void **)&place))) {
			result = IOleWindow_GetWindow(place, window);
			IOleWindow_Release(place);
			break;
		}
		result = IAccessible_get_accParent(object, &above);
		if (result == S_OK && above)
			result = IDispatch_QueryInterface(above, &IID_IAccessible, (void **)&parent);
		else if (SUCCEEDED(result))
			result = E_FAIL;
		if (above)
			IDispatch_Release(above);
		if (FAILED(result))
			break;
		IAccessible_Release(object);
		object = parent;
	}
	IAccessible_Release(object);
	return result;
}

HRESULT WINAPI AccessibleChildren(IAccessible *container, LONG start, LONG count, VARIANT *children, LONG *obtained)
{
	IEnumVARIANT *list = NULL;
	LONG total = 0;
	if (!container || !children || !obtained || start < 0 || count < 0)
		return E_INVALIDARG;
	*obtained = 0;
	for (LONG at = 0; at < count; ++at)
		VariantInit(&children[at]);
	if (SUCCEEDED(IAccessible_QueryInterface(container, &IID_IEnumVARIANT, (void **)&list))) {
		ULONG got = 0;
		IEnumVARIANT_Reset(list);
		if (!start || IEnumVARIANT_Skip(list, start) == S_OK)
			IEnumVARIANT_Next(list, count, children, &got);
		IEnumVARIANT_Release(list);
		*obtained = (LONG)got;
		return *obtained == count ? S_OK : S_FALSE;
	}
	if (FAILED(IAccessible_get_accChildCount(container, &total)))
		return E_FAIL;
	for (LONG at = start; at < total && *obtained < count; ++at) {
		VARIANT place, *child = &children[*obtained];
		IDispatch *object = NULL;
		V_VT(&place) = VT_I4;
		V_I4(&place) = at + 1;
		/* A child without an object of its own goes by its number. */
		if (IAccessible_get_accChild(container, place, &object) == S_OK && object) {
			V_VT(child) = VT_DISPATCH;
			V_DISPATCH(child) = object;
		} else {
			*child = place;
		}
		++*obtained;
	}
	return *obtained == count ? S_OK : S_FALSE;
}

/* Goes from an object to the one of its children at a point as long as there is one. */
HRESULT WINAPI AccessibleObjectFromPoint(POINT point, IAccessible **object, VARIANT *child)
{
	HWND window = WindowFromPoint(point);
	IAccessible *found = NULL;
	HRESULT result;
	if (!object || !child)
		return E_INVALIDARG;
	*object = NULL;
	VariantInit(child);
	if (!window)
		return E_FAIL;
	result = window_object(window, (DWORD)OBJID_WINDOW, &IID_IAccessible, (void **)&found);
	for (int depth = 0; SUCCEEDED(result) && depth < 64; ++depth) {
		IAccessible *inner = NULL;
		VARIANT hit;
		VariantInit(&hit);
		if (IAccessible_accHitTest(found, point.x, point.y, &hit) != S_OK || V_VT(&hit) != VT_DISPATCH || !V_DISPATCH(&hit)) {
			V_VT(child) = VT_I4;
			V_I4(child) = V_VT(&hit) == VT_I4 ? V_I4(&hit) : CHILDID_SELF;
			break;
		}
		V_VT(child) = VT_I4;
		V_I4(child) = CHILDID_SELF;
		result = IDispatch_QueryInterface(V_DISPATCH(&hit), &IID_IAccessible, (void **)&inner);
		VariantClear(&hit);
		if (SUCCEEDED(result)) {
			IAccessible_Release(found);
			found = inner;
		}
	}
	*object = found;
	return found ? S_OK : result;
}

HRESULT WINAPI AccessibleObjectFromEvent(HWND window, DWORD identifier, DWORD number, IAccessible **object, VARIANT *child)
{
	IDispatch *inner = NULL;
	IAccessible *own = NULL;
	HRESULT result;
	if (!object || !child)
		return E_INVALIDARG;
	*object = NULL;
	V_VT(child) = VT_I4;
	V_I4(child) = (LONG)number;
	result = AccessibleObjectFromWindow(window, identifier, &IID_IAccessible, (void **)object);
	if (FAILED(result) || !number)
		return result;
	if (IAccessible_get_accChild(*object, *child, &inner) == S_OK && inner) {
		if (SUCCEEDED(IDispatch_QueryInterface(inner, &IID_IAccessible, (void **)&own))) {
			IAccessible_Release(*object);
			*object = own;
			V_I4(child) = CHILDID_SELF;
		}
		IDispatch_Release(inner);
	}
	return S_OK;
}

void WINAPI GetOleaccVersionInfo(DWORD *version, DWORD *build)
{
	if (version)
		*version = MAKELONG(0, 7);
	if (build)
		*build = 0;
}

HANDLE WINAPI GetProcessHandleFromHwnd(HWND window)
{
	DWORD process = 0;
	return GetWindowThreadProcessId(window, &process) ? OpenProcess(PROCESS_DUP_HANDLE | PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE | SYNCHRONIZE, FALSE, process) : NULL;
}

BOOL WINAPI AccSetRunningUtilityState(HWND window, DWORD mask, DWORD state) { return TRUE; }

HRESULT WINAPI AccNotifyTouchInteraction(HWND window, HWND destination, POINT origin) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		InitializeCriticalSection(&guard);
	return TRUE;
}

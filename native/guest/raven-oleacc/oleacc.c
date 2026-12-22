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

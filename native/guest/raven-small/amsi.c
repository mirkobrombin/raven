/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* amsi.dll: scripts and downloads shown to a virus scanner, on a system without one. Every scan ends with nothing found. */
#include <windows.h>

#define EXPORT __declspec(dllexport)
#define TAG 0x49534D41
/* AMSI_RESULT_NOT_DETECTED */
#define NOTHING_FOUND 1

typedef struct {
	DWORD tag, sessions;
	WCHAR name[1];
} context;

static BOOL known(const context *self) { return self && self->tag == TAG; }

EXPORT HRESULT WINAPI AmsiInitialize(LPCWSTR name, context **out)
{
	context *made;
	if (!name || !out)
		return E_INVALIDARG;
	if (!(made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made + lstrlenW(name) * sizeof *name)))
		return E_OUTOFMEMORY;
	made->tag = TAG;
	lstrcpyW(made->name, name);
	*out = made;
	return S_OK;
}

EXPORT void WINAPI AmsiUninitialize(context *self)
{
	if (!known(self))
		return;
	self->tag = 0;
	HeapFree(GetProcessHeap(), 0, self);
}

EXPORT HRESULT WINAPI AmsiOpenSession(context *self, HANDLE *out)
{
	if (!known(self) || !out)
		return E_INVALIDARG;
	*out = (HANDLE)(ULONG_PTR)InterlockedIncrement((LONG *)&self->sessions);
	return S_OK;
}

EXPORT void WINAPI AmsiCloseSession(context *self, HANDLE session) {}

EXPORT HRESULT WINAPI AmsiScanBuffer(context *self, PVOID bytes, ULONG length, LPCWSTR name, HANDLE session, int *result)
{
	if (!known(self) || !bytes || !length || !result)
		return E_INVALIDARG;
	*result = NOTHING_FOUND;
	return S_OK;
}

EXPORT HRESULT WINAPI AmsiScanString(context *self, LPCWSTR text, LPCWSTR name, HANDLE session, int *result)
{
	return text ? AmsiScanBuffer(self, (PVOID)text, lstrlenW(text) * sizeof *text, name, session, result) : E_INVALIDARG;
}

EXPORT HRESULT WINAPI AmsiNotifyOperation(context *self, PVOID bytes, ULONG length, LPCWSTR name, int *result)
{
	return AmsiScanBuffer(self, bytes, length, name, NULL, result);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }

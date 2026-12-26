/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <windows.h>

/* The string helpers comctl32 exports by ordinal, and the owned strings that the controls keep. */

LPVOID WINAPI Alloc(DWORD size);
LPVOID WINAPI ReAlloc(LPVOID memory, DWORD size);
BOOL WINAPI Free(LPVOID memory);

/* ---- owned strings ---- */

INT WINAPI Str_GetPtrA(LPCSTR source, LPSTR out, INT capacity)
{
	if (!out || capacity <= 0)
		return source ? lstrlenA(source) + 1 : 0;
	if (!source) {
		out[0] = 0;
		return 0;
	}
	INT size = lstrlenA(source) + 1, taken = size < capacity ? size : capacity;
	CopyMemory(out, source, taken - 1);
	out[taken - 1] = 0;
	return taken;
}

INT WINAPI Str_GetPtrW(LPCWSTR source, LPWSTR out, INT capacity)
{
	if (!out || capacity <= 0)
		return source ? lstrlenW(source) + 1 : 0;
	if (!source) {
		out[0] = 0;
		return 0;
	}
	INT size = lstrlenW(source) + 1, taken = size < capacity ? size : capacity;
	CopyMemory(out, source, (taken - 1) * sizeof(WCHAR));
	out[taken - 1] = 0;
	return taken;
}

/* Keeps a private copy in *slot, which may hold an earlier one; no source frees it. */
static BOOL set_owned(void **slot, const void *source, SIZE_T bytes)
{
	if (!source) {
		Free(*slot);
		*slot = NULL;
		return TRUE;
	}
	void *copy = *slot ? ReAlloc(*slot, (DWORD)bytes) : Alloc((DWORD)bytes);
	if (!copy)
		return FALSE;
	CopyMemory(copy, source, bytes);
	*slot = copy;
	return TRUE;
}

BOOL WINAPI Str_SetPtrA(LPSTR *slot, LPCSTR source)
{
	return set_owned((void **)slot, source, source ? lstrlenA(source) + 1 : 0);
}

BOOL WINAPI Str_SetPtrW(LPWSTR *slot, LPCWSTR source)
{
	return set_owned((void **)slot, source, source ? (lstrlenW(source) + 1) * sizeof(WCHAR) : 0);
}

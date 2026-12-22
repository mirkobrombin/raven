/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: how the stubs of a library write handles, data and interfaces into a call and read them back. Within a process a
 * handle to data is written as it is; for another process its data is. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "oleobject.h"

/* What a value is written as: a mark that says how, then either the handle or, for its data, whether there is any and the bytes. */
#define INPROC_MARK (sizeof(void *) == 8 ? WDT_INPROC64_CALL : WDT_INPROC_CALL)

static ULONG aligned(ULONG at, ULONG to)
{
	return (at + to - 1) & ~(to - 1);
}

static BYTE *aligned_in(BYTE *at, ULONG to)
{
	return (BYTE *)(((ULONG_PTR)at + to - 1) & ~(ULONG_PTR)(to - 1));
}

static BYTE *put_number(BYTE *at, ULONG value)
{
	CopyMemory(at, &value, 4);
	return at + 4;
}

static BYTE *get_number(BYTE *at, ULONG *value)
{
	CopyMemory(value, at, 4);
	return at + 4;
}

static BOOL within_process(const ULONG *flags)
{
	return LOWORD(*flags) == MSHCTX_INPROC;
}

/* --- Handles of the desktop, which every process may use. --- */

#define DESKTOP_HANDLE(type) \
	ULONG __RPC_USER type##_UserSize(ULONG *flags, ULONG start, type *handle) \
	{ \
		return aligned(start, 4) + 8; \
	} \
	BYTE *__RPC_USER type##_UserMarshal(ULONG *flags, BYTE *buffer, type *handle) \
	{ \
		return put_number(put_number(aligned_in(buffer, 4), WDT_REMOTE_CALL), (ULONG)(ULONG_PTR)*handle); \
	} \
	BYTE *__RPC_USER type##_UserUnmarshal(ULONG *flags, BYTE *buffer, type *handle) \
	{ \
		ULONG mark, value; \
		buffer = get_number(get_number(aligned_in(buffer, 4), &mark), &value); \
		if (mark != WDT_REMOTE_CALL && mark != WDT_INPROC_CALL) \
			RaiseException(RPC_S_INVALID_TAG, 0, 0, NULL); \
		*handle = (type)(LONG_PTR)(LONG)value; \
		return buffer; \
	} \
	void __RPC_USER type##_UserFree(ULONG *flags, type *handle) \
	{ \
	}

DESKTOP_HANDLE(HWND)
DESKTOP_HANDLE(HMENU)
DESKTOP_HANDLE(HACCEL)
DESKTOP_HANDLE(HBRUSH)
DESKTOP_HANDLE(HICON)
DESKTOP_HANDLE(HDC)

/* --- Handles to data. --- */

static ULONG data_size(const ULONG *flags, ULONG start, CLIPFORMAT format, HANDLE handle)
{
	if (within_process(flags))
		return aligned(aligned(start, 4) + 4, sizeof(void *)) + sizeof(void *);
	return aligned(start, 4) + 12 + (handle ? raven_handle_size(format, handle) : 0);
}

static BYTE *data_write(const ULONG *flags, BYTE *buffer, CLIPFORMAT format, HANDLE handle)
{
	BYTE *at = aligned_in(buffer, 4);
	ULONG size = 0;
	if (within_process(flags)) {
		at = aligned_in(put_number(at, INPROC_MARK), sizeof handle);
		CopyMemory(at, &handle, sizeof handle);
		return at + sizeof handle;
	}
	BYTE *bytes = handle ? raven_handle_bytes(format, handle, &size) : NULL;
	at = put_number(put_number(put_number(at, WDT_REMOTE_CALL), handle != NULL), size);
	if (bytes)
		CopyMemory(at, bytes, size);
	HeapFree(GetProcessHeap(), 0, bytes);
	return at + size;
}

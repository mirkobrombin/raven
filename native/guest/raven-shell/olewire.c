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

static BYTE *data_read(BYTE *buffer, CLIPFORMAT format, HANDLE *handle)
{
	ULONG mark, present, size;
	BYTE *at = get_number(aligned_in(buffer, 4), &mark);
	*handle = NULL;
	if (mark == INPROC_MARK) {
		at = aligned_in(at, sizeof *handle);
		CopyMemory(handle, at, sizeof *handle);
		return at + sizeof *handle;
	}
	if (mark != WDT_REMOTE_CALL)
		RaiseException(RPC_S_INVALID_TAG, 0, 0, NULL);
	at = get_number(get_number(at, &present), &size);
	if (present)
		*handle = raven_handle_from(format, at, size);
	return at + size;
}

static void data_free(const ULONG *flags, CLIPFORMAT format, HANDLE handle)
{
	STGMEDIUM medium = {0};
	if (within_process(flags) || !handle)
		return;
	medium.hGlobal = handle;
	medium.tymed = raven_picture_medium(format);
	if (format == CF_PALETTE)
		medium.tymed = TYMED_GDI;
	else if (medium.tymed == TYMED_NULL)
		medium.tymed = TYMED_HGLOBAL;
	ReleaseStgMedium(&medium);
}

#define DATA_HANDLE(type, format) \
	ULONG __RPC_USER type##_UserSize(ULONG *flags, ULONG start, type *handle) \
	{ \
		return data_size(flags, start, format, *handle); \
	} \
	BYTE *__RPC_USER type##_UserMarshal(ULONG *flags, BYTE *buffer, type *handle) \
	{ \
		return data_write(flags, buffer, format, *handle); \
	} \
	BYTE *__RPC_USER type##_UserUnmarshal(ULONG *flags, BYTE *buffer, type *handle) \
	{ \
		HANDLE value; \
		buffer = data_read(buffer, format, &value); \
		*handle = value; \
		return buffer; \
	} \
	void __RPC_USER type##_UserFree(ULONG *flags, type *handle) \
	{ \
		data_free(flags, format, *handle); \
	}

DATA_HANDLE(HGLOBAL, CF_DIB)
DATA_HANDLE(HBITMAP, CF_BITMAP)
DATA_HANDLE(HPALETTE, CF_PALETTE)
DATA_HANDLE(HMETAFILEPICT, CF_METAFILEPICT)
DATA_HANDLE(HENHMETAFILE, CF_ENHMETAFILE)

/* --- Formats: a registered one goes to another process by its name. --- */

static ULONG format_name(CLIPFORMAT format, const ULONG *flags, WCHAR *name)
{
	return !within_process(flags) && format >= 0xc000 ? (ULONG)GetClipboardFormatNameW(format, name, 255) + 1 : 0;
}

ULONG __RPC_USER CLIPFORMAT_UserSize(ULONG *flags, ULONG start, CLIPFORMAT *format)
{
	WCHAR name[256];
	return aligned(start, 4) + 12 + format_name(*format, flags, name) * sizeof(WCHAR);
}

BYTE *__RPC_USER CLIPFORMAT_UserMarshal(ULONG *flags, BYTE *buffer, CLIPFORMAT *format)
{
	WCHAR name[256];
	const ULONG length = format_name(*format, flags, name);
	BYTE *at = put_number(put_number(put_number(aligned_in(buffer, 4), length ? WDT_REMOTE_CALL : WDT_INPROC_CALL), *format), length);
	CopyMemory(at, name, length * sizeof(WCHAR));
	return at + length * sizeof(WCHAR);
}

BYTE *__RPC_USER CLIPFORMAT_UserUnmarshal(ULONG *flags, BYTE *buffer, CLIPFORMAT *format)
{
	WCHAR name[256];
	ULONG mark, value, length;
	BYTE *at = get_number(get_number(get_number(aligned_in(buffer, 4), &mark), &value), &length);
	if ((mark != WDT_REMOTE_CALL && mark != WDT_INPROC_CALL) || length > ARRAYSIZE(name))
		RaiseException(RPC_S_INVALID_TAG, 0, 0, NULL);
	CopyMemory(name, at, length * sizeof(WCHAR));
	*format = (CLIPFORMAT)(length ? RegisterClipboardFormatW(name) : value);
	return at + length * sizeof(WCHAR);
}

void __RPC_USER CLIPFORMAT_UserFree(ULONG *flags, CLIPFORMAT *format)
{
}
